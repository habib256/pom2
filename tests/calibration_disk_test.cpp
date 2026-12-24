// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The calibration disk (docs/calibration_disk.md, tools/calibration/), BOOTED
// in POM2 and walked pattern by pattern. The disk is a measuring instrument
// for real monitors, so what is pinned here is that it measures what it says:
//
//   * it boots through POM2's own loader and boot PROM, finds a //e, measures
//     the frame on $C019 and names the standard (PAL 20280 / NTSC 17030);
//   * every soft-switch access of every pattern lands on the line and hpos
//     its descriptor declares (the same data patterns.py writes into the
//     documentation table), in every collected frame, with nothing else —
//     no drift, no missing or extra access;
//   * the per-frame hooks do what they say (K TEXT frames in 100, a page
//     flip every frame, an 8-line bar moving down 2 lines a frame);
//   * the free bench follows its keys, and its two accesses land where its
//     header says;
//   * the disk is never written.
//
//   * group G (the text band): every band screen's accesses where its six
//     descriptor bytes say, from the schedule written out here a second time
//     (band_iie.s and patterns.py are the other two), and the numbers the
//     disk shows under the picture — COMPUTED by the disk's own rule —
//     equal to what ColourBurst.h computes on the frame the kernel made;
//     the lab's keys, film and hold;
//   * the quick test: driven by keys, its code read off the text page,
//     decoded here, equal to the answers typed — and, run as
//     `test_calibration_disk --quick-code jvc|philips`, typed from what
//     POM2's monitor model predicts (BurstPredict.h), the code printed for
//     tests/calibration_burst_decode.py to decode.
//
// On //e PAL with an NMOS 6502 (the unenhanced ROM) and a 65C02 (the
// enhanced one), and on //e NTSC with a 65C02. The payload is the committed
// build product tools/calibration/calib_payload.bin (tools/calibration/
// build.sh makes it from the sources; CI has no ca65), loaded at $4000 and
// entered at $6000 (its first 8 KB go to the language card at start).

#include "TestTempPath.h"
#include "BurstPredict.h"
#include "ColourBurst.h"
#include "DiskBuilder.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "M6502.h"
#include "Memory.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool ok, const std::string& what)
{
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    ++failures;
}

std::string findFile(const std::string& rel)
{
    for (const char* root : { "", "../", "../../" }) {
        const std::string p = root + rel;
        std::error_code ec;
        if (fs::is_regular_file(p, ec)) return p;
    }
    return {};
}

std::vector<uint8_t> readFile(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {});
}

// ── the payload's own description of itself ──────────────────────────────
constexpr uint16_t kLoad = 0x4000;    // the file's first byte
constexpr uint16_t kEntry = 0x6000;   // the header, and the code
// status block (tools/calibration/engine.inc)
constexpr uint16_t ST_CUR = 0x10, ST_RUN = 0x11, ST_STD = 0x12, ST_O = 0x13, ST_AUX = 0x14,
                   ST_CPU = 0x15, ST_S1 = 0x17, ST_H1 = 0x18, ST_S2 = 0x19, ST_H2 = 0x1A,
                   ST_L = 0x1B, ST_N = 0x1C, ST_P = 0x1D, ST_FLD = 0x1E, ST_GEN = 0x1F,
                   INLIST = 0x37;
// group G (tools/calibration/band_iie.s)
constexpr uint16_t LAB_N = 0x5F, LAB_M = 0x60, LAB_G = 0x61, LAB_T = 0x62, LAB_E = 0x63,
                   LAB_K = 0x64, LAB_FLD = 0x65, FILM = 0x66, C_S1 = 0x68, C_SR = 0x69,
                   C_SX = 0x6A, C_NOB = 0x6B, C_TRAP = 0x6C, Q_ON = 0x6D, Q_IDX = 0x6E,
                   Q_MODE = 0x6F, Q_MARK = 0x70, LANG = 0x79, GINFO = 0x0200, Q_ANS = 0x0200 + 3 * 40,
                   AUX_RD = Q_ANS + 3 * 16 + 36,
                   Q_WHAT = Q_ANS + 16, CODEBUF = Q_ANS + 48;
constexpr uint8_t M_KEPT = 1, M_BEFORE = 2, M_COL80 = 4, M_FRINGE = 8, M_LAB = 0x10, M_LOW = 0x20;

struct Access { int c; uint8_t sw; };
struct Kind { bool relative = false; std::vector<Access> acc; };
struct Pattern {
    std::string id;
    uint8_t flags = 0;
    int origin = 0, hook = 0, hookK = 0, hookOp = 0, vfirst = 0, vlast = -1;
    std::vector<Kind> kinds;
    std::vector<int> lineKind;   // 192, -1 = plain
    // a band screen (flags $40): n, mode, g, t, e, k
    bool band = false;
    int bn = 0, bm = 0, bg = 0, bt = 0, be = 0, bk = 0;
};

struct Payload {
    std::vector<uint8_t> bytes;
    std::vector<Pattern> patterns;
    uint8_t at(uint16_t addr) const { return bytes.at(static_cast<size_t>(addr - kLoad)); }
    uint16_t word(uint16_t addr) const { return static_cast<uint16_t>(at(addr) | (at(addr + 1) << 8)); }
};

bool decode(Payload& p)
{
    const size_t head = kEntry - kLoad;   // the header: the entry's JMP, then the signature
    if (p.bytes.size() < head + 32 || std::memcmp(&p.bytes[head + 3], "POM2CAL", 7) != 0) return false;
    const int count = p.at(0x600B);
    const uint16_t lo = p.word(0x600C), hi = p.word(0x600E);
    for (int i = 0; i < count; ++i) {
        const uint16_t d = static_cast<uint16_t>(p.at(lo + i) | (p.at(hi + i) << 8));
        Pattern pat;
        pat.id = std::string(1, static_cast<char>(p.at(d))) + std::to_string(p.at(d + 1));
        pat.flags  = p.at(d + 2);
        pat.origin = static_cast<int8_t>(p.at(d + 3));
        pat.hook   = p.at(d + 4);
        pat.hookK  = p.at(d + 5);
        pat.hookOp = p.at(d + 6);
        pat.vfirst = p.at(d + 7);
        pat.vlast  = p.at(d + 8) == 0xFF ? -1 : p.at(d + 8);
        if (pat.flags & 0x40) {
            pat.band = true;
            pat.bn = p.at(d + 18), pat.bm = p.at(d + 19);
            pat.bg = static_cast<int8_t>(p.at(d + 20)), pat.bt = p.at(d + 21);
            pat.be = static_cast<int8_t>(p.at(d + 22)), pat.bk = p.at(d + 23);
        }
        const int nk = p.at(d + 9);
        uint16_t k = p.word(d + 14);
        for (int j = 0; j < nk; ++j) {
            Kind kind;
            const uint8_t n = p.at(k);
            kind.relative = (n & 0x80) != 0;
            for (int a = 0; a < (n & 0x7F); ++a)
                kind.acc.push_back({ p.at(k + 1 + 2 * a), p.at(k + 2 + 2 * a) });
            k = static_cast<uint16_t>(k + 1 + 2 * (n & 0x7F));
            pat.kinds.push_back(kind);
        }
        uint16_t r = p.word(d + 16);
        while (pat.lineKind.size() < 192) {
            const int cnt = p.at(r), kk = p.at(r + 1);
            for (int j = 0; j < cnt; ++j) pat.lineKind.push_back(kk == 0xFF ? -1 : kk);
            r = static_cast<uint16_t>(r + 2);
        }
        p.patterns.push_back(pat);
    }
    return true;
}

// ── a switch and the video events it throws ─────────────────────────────
using K = Memory::VideoEventKind;
using Ev = std::tuple<int, int, int>;   // cycle within the frame, kind, value

void eventsOf(uint8_t sw, int cycle, std::vector<Ev>& out)
{
    auto add = [&](K k, bool v) { out.emplace_back(cycle, static_cast<int>(k), v ? 1 : 0); };
    switch (sw) {
        case 0x50: add(K::TextMode, false); break;
        case 0x51: add(K::TextMode, true); break;
        case 0x52: add(K::MixedMode, false); break;
        case 0x53: add(K::MixedMode, true); break;
        case 0x54: add(K::Page2, false); break;
        case 0x55: add(K::Page2, true); break;
        case 0x56: add(K::HiRes, false); break;
        case 0x57: add(K::HiRes, true); break;
        case 0x5E: add(K::An3, false); add(K::Dhgr, true); break;
        case 0x5F: add(K::An3, true); add(K::Dhgr, false); break;
        case 0x0C: add(K::EightyCol, false); break;
        case 0x0D: add(K::EightyCol, true); break;
        case 0x0E: add(K::AltChar, false); break;
        case 0x0F: add(K::AltChar, true); break;
        case 0x00: add(K::EightyStore, false); break;
        case 0x01: add(K::EightyStore, true); break;
        default: check(false, "unknown switch in a descriptor"); break;
    }
}

// ── the machine ─────────────────────────────────────────────────────────
struct Config {
    const char* name;
    const char* rom;
    M6502::CpuMode cpu;
    VideoStandard std;
    bool card1K = false;       ///< Apple's 1K 80-column card in the aux slot
    int badProbe = 0;          ///< bit mask of failed 64K probes
};

// Apple's 80-Column Text Card: 1 KB that answers every aux address, so it
// repeats every $400 ([B] Sather, Understanding the Apple IIe p. 5-38, OCR).
// A15 "inverted" only to have Memory's aux writes ask ownCell; it changes
// nothing in the low ten bits.
struct OneKCard final : Memory::AuxSlotPort {
    std::array<uint8_t, 0x400> cells{};
    void c07eWrite(uint8_t) override {}
    bool flipsA15() const override { return true; }
    bool answersStatus(uint8_t&) const override { return false; }
    bool divertsAux() const override { return true; }
    int badProbe = 0, probe = 0;
    uint8_t high = 0, bad = 0;
    uint8_t* ownCell(uint16_t phys) override {
        if (!badProbe) return &cells[phys & 0x3FF];
        if (phys == 0x8800) return &cells[0];
        if (phys != 0x8C00) return nullptr;
        if (high == 0xA5) {   // first read after each probe writes A5
            high = 0;
            ++probe;
            return probe <= 3 && (badProbe & (1 << (probe - 1))) ? &bad : &good;
        }
        return &high;
    }
    uint8_t good = 0xA5;
};

struct Machine {
    OneKCard oneK;             // before mem: it outlives it
    Memory mem;
    std::unique_ptr<M6502> cpu;
    DiskIICard* card = nullptr;
    int lines = 312;
    uint64_t frameCycles = 20280;
    uint64_t lastSeen = 0;
    bool taken = false;
    int bootFrames = 0;
    std::map<uint64_t, std::vector<Ev>> frames;   // frame number -> events

    uint8_t ram(uint16_t a) { return mem.mainRamData()[a]; }

    void collect()
    {
        // takeVideoEvents() is the last PUBLISHED frame, a copy: the same
        // frame comes back until the next one is published. Several events
        // can share a cycle ($C05E throws two), so take only those strictly
        // after the newest one already taken.
        uint64_t newest = lastSeen;
        for (const auto& e : mem.takeVideoEvents()) {
            if (e.kind == K::Cut) continue;
            if (taken && e.emuCycle <= lastSeen) continue;
            const uint64_t f = e.emuCycle / frameCycles;
            frames[f].emplace_back(static_cast<int>(e.emuCycle % frameCycles),
                                   static_cast<int>(e.kind), e.value ? 1 : 0);
            newest = std::max(newest, e.emuCycle);
        }
        if (newest != lastSeen || !taken) taken = taken || newest != 0;
        lastSeen = newest;
    }
    void runFrames(int n)
    {
        for (int i = 0; i < 2 * n; ++i) {
            cpu->run(static_cast<int>(frameCycles / 2));
            collect();
        }
    }
    uint64_t frameNow() { return mem.getCycleCounter() / frameCycles; }
    void key(uint8_t k) { mem.queueKey(k); }
};

// Expected events of one frame of pattern p (cycle within the frame).
std::vector<Ev> expected(const Pattern& p, int lines, int origin)
{
    std::vector<Ev> out;
    const int frame = lines * 65;
    for (int y = 0; y < 192; ++y) {
        const int k = p.lineKind[static_cast<size_t>(y)];
        if (k < 0) continue;
        for (const auto& a : p.kinds[static_cast<size_t>(k)].acc)
            eventsOf(a.sw, (y * 65 + a.c) % frame, out);
    }
    for (const auto& a : p.kinds[static_cast<size_t>(p.vfirst)].acc) {
        const int c = p.kinds[static_cast<size_t>(p.vfirst)].relative ? origin + 6 + a.c : a.c;
        eventsOf(a.sw, (192 * 65 + c + frame) % frame, out);
    }
    if (p.vlast >= 0)
        for (const auto& a : p.kinds[static_cast<size_t>(p.vlast)].acc)
            eventsOf(a.sw, ((lines - 1) * 65 + a.c) % frame, out);
    std::sort(out.begin(), out.end());
    return out;
}

std::string evText(const Ev& e)
{
    static const char* names[] = { "TEXT", "MIXED", "PAGE2", "HIRES", "80COL", "DHGR", "AN3",
                                   "80STORE", "ALTCHAR", "AN2", "CUT" };
    const int c = std::get<0>(e);
    char buf[64];
    std::snprintf(buf, sizeof buf, "line %d hpos %d %s=%d", c / 65, c % 65,
                  names[std::get<1>(e) % 11], std::get<2>(e));
    return buf;
}

bool sameFrame(const std::vector<Ev>& want, std::vector<Ev> got, const std::string& what)
{
    std::sort(got.begin(), got.end());
    if (got == want) return true;
    std::fprintf(stderr, "FAIL: %s: %zu events, %zu expected\n", what.c_str(), got.size(), want.size());
    size_t shown = 0;
    for (const auto& e : want)
        if (!std::binary_search(got.begin(), got.end(), e) && shown++ < 6)
            std::fprintf(stderr, "    missing  %s\n", evText(e).c_str());
    for (const auto& e : got)
        if (!std::binary_search(want.begin(), want.end(), e) && shown++ < 12)
            std::fprintf(stderr, "    extra    %s\n", evText(e).c_str());
    ++failures;
    return false;
}

// Wait for the kernel of pattern `index` (a new generation), then let the
// sync converge (<= 8 frames) and the frames settle.
bool waitKernel(Machine& m, int index, uint8_t gen, const std::string& what)
{
    for (int i = 0; i < 400; ++i) {
        m.runFrames(1);
        if (m.ram(ST_RUN) == 1 && m.ram(ST_GEN) != gen && (index < 0 || m.ram(ST_CUR) == index)) {
            m.runFrames(14);
            m.frames.clear();
            return true;
        }
    }
    check(false, what + ": the kernel never started");
    return false;
}

/// Frames fully inside the collection window, in order.
std::vector<std::vector<Ev>> collected(Machine& m, int n)
{
    m.frames.clear();
    const uint64_t first = m.frameNow() + 1;
    m.runFrames(n + 2);
    std::vector<std::vector<Ev>> out;
    for (uint64_t f = first; f < first + static_cast<uint64_t>(n); ++f) out.push_back(m.frames[f]);
    return out;
}

// POM2's burst gate (ColourBurst.h) over one collected frame: the states of
// every visible line, as the documentation table states them.
std::vector<int> burstStates(const std::vector<Ev>& frame, int lines)
{
    std::vector<pom2::TextEdge> edges;
    for (const auto& e : frame)
        if (std::get<1>(e) == static_cast<int>(K::TextMode))
            edges.push_back({ static_cast<uint64_t>(std::get<0>(e)), std::get<2>(e) == 1, false });
    // the level at line 0: the last TEXT access of the frame before (VBL)
    bool text0 = false;
    for (const auto& e : edges)
        if (e.cycle >= 192u * 65u) text0 = e.text;
    const auto f = pom2::computeColourBurst(text0, edges.data(), edges.size(), lines);
    std::vector<int> out;
    for (int y = 0; y < 192; ++y) out.push_back(f.lines[static_cast<size_t>(y)].states());
    return out;
}

// What the documentation says these patterns do to the burst, line by line
// (docs/calibration_disk.md), checked with POM2's own gate on the frame the
// kernel really made. Hard-coded on purpose: a pattern table that drifts
// from the documentation fails here even though the kernel follows it.
void checkBurstClaims(const Pattern& p, const std::vector<Ev>& frame, int lines, const std::string& tag)
{
    const auto st = burstStates(frame, lines);
    auto expectLines = [&](int y0, int y1, int states) {
        for (int y = y0; y < y1; ++y)
            if (st[static_cast<size_t>(y)] != states) {
                check(false, tag + ": line " + std::to_string(y) + " has " +
                                 std::to_string(st[static_cast<size_t>(y)]) + " burst states, the doc says " +
                                 std::to_string(states));
                return;
            }
    };
    const char g = p.id[0];
    const int n = std::stoi(p.id.substr(1));
    if (g == 'B' && n <= 14) {
        static const int counts[] = { 1, 2, 3, 4, 8, 16, 32 };
        const int start = n <= 7 ? 64 : 65, count = counts[(n - 1) % 7];
        expectLines(0, start, 4);
        expectLines(start, start + count, 0);
        expectLines(start + count, 192, 4);
    } else if (g == 'B' && n == 15) {
        expectLines(0, 64, 4), expectLines(64, 192, 0);
    } else if (g == 'B' && n == 16) {
        expectLines(0, 192, 4);
    } else if (g == 'B' && n == 17) {
        expectLines(0, 96, 0), expectLines(96, 192, 4);
    } else if (g == 'C' && n <= 3) {
        expectLines(64, 65, 4 - n), expectLines(65, 192, 4);
    } else if (g == 'C' && n <= 6) {
        expectLines(0, 64, 4), expectLines(64, 192, 7 - n);
    } else if (g == 'C' && n <= 9) {
        expectLines(64, 65, 0), expectLines(65, 66, 10 - n), expectLines(66, 192, 4);
    } else if (g == 'C' && n <= 12) {
        expectLines(64, 192, n - 9);
    } else if (g == 'C' && n >= 14) {
        const int h = n - 4;   // C14 = hpos 10 ... C22 = hpos 18
        const int states = h <= 12 ? 4 : (h >= 16 ? 0 : 16 - h);
        expectLines(0, 64, 4), expectLines(64, 192, states);
    } else if (g == 'A' || g == 'D' || g == 'F') {
        if (g == 'D' && n >= 11) expectLines(0, 41, 4), expectLines(41, 192, 0);   // text to the end
        else expectLines(0, 192, 4);
    }
}

void checkFixed(Machine& m, const Pattern& p, const std::string& tag)
{
    const auto want = expected(p, m.lines, p.origin);
    check(m.ram(ST_O) == static_cast<uint8_t>(p.origin), tag + ": origin in the status block");
    int i = 0;
    const auto frames = collected(m, 6);
    for (const auto& got : frames)
        if (!sameFrame(want, got, tag + " frame " + std::to_string(i++))) break;
    if (!frames.empty()) checkBurstClaims(p, frames.back(), m.lines, tag);
}

// A few accesses written out by hand, against the decoded descriptors.
void spotChecks(const Payload& pay)
{
    auto find = [&](const std::string& id) -> const Pattern* {
        for (const auto& p : pay.patterns)
            if (p.id == id) return &p;
        return nullptr;
    };
    auto has = [&](const std::string& id, int line, int hpos, uint8_t sw) {
        const Pattern* p = find(id);
        bool ok = false;
        if (p && line < 192 && p->lineKind[static_cast<size_t>(line)] >= 0)
            for (const auto& a : p->kinds[static_cast<size_t>(p->lineKind[static_cast<size_t>(line)])].acc)
                ok = ok || (a.c == hpos && a.sw == sw);
        if (p && line == 192)
            for (const auto& a : p->kinds[static_cast<size_t>(p->vfirst)].acc)
                ok = ok || (a.c == hpos && a.sw == sw);
        check(ok, "spot check: " + id + " line " + std::to_string(line) + " hpos " + std::to_string(hpos));
    };
    check(pay.patterns.size() == 85, "85 patterns");
    check(pay.patterns[66].id == "G1" && pay.patterns[66].band && (pay.patterns[66].bm & M_LAB) &&
              pay.patterns[66].hook == 4,
          "G1 is the lab, with the film hook");
    auto band = [&](const std::string& id, int nn, int mode, int g, int t, int e) {
        const Pattern* p = find(id);
        check(p && p->band && p->bn == nn && (p->bm & 0x2F) == mode && p->bg == g && p->bt == t && p->be == e,
              "spot check: band " + id);
    };
    band("G2", 0, M_BEFORE, 2, 19, 2);                      // the reference
    band("G3", 1, M_BEFORE, 2, 19, 2);                      // a run of one burst-less line
    band("G10", 40, M_KEPT, 10, 19, 2);                     // schedule B
    band("G11", 40, M_KEPT, 10, 15, 2);
    band("G13", 17, M_BEFORE | M_LOW, 2, 19, 2);            // ending at line 191
    band("G14", 40, M_KEPT | M_FRINGE, 2, 19, 2);           // schedule A
    band("G16", 40, M_KEPT | M_FRINGE, 6, 19, 2);
    has("A1", 192, 6, 0x50);                         // the base state: TEXT off at hpos 6
    has("B1", 64, 11, 0x51), has("B1", 64, 18, 0x50);
    has("B8", 65, 11, 0x51);
    has("C1", 64, 9, 0x51), has("C1", 64, 13, 0x50);
    has("C3", 64, 15, 0x50);
    has("C10", 64, 13, 0x51), has("C10", 64, 22, 0x50);
    has("C14", 64, 6, 0x51), has("C14", 64, 10, 0x50), has("C22", 191, 18, 0x50);
    has("D1", 40, 20, 0x57), has("D1", 40, 30, 0x56), has("D1", 184, 48, 0x56);
    has("D5", 40, 4, 0x50), has("D5", 40, 30, 0x51);
    has("D11", 47, 30, 0x0D), has("D11", 48, 31, 0x0D);
    has("B16", 192, 11, 0x51);
}

// E1-E3: TEXT on at line 192 in exactly K frames of every 100, and nothing else moves.
void checkTextFrames(Machine& m, const Pattern& p, const std::string& tag)
{
    const int c192 = 192 * 65 + p.kinds[static_cast<size_t>(p.vfirst)].acc[0].c;
    auto base = expected(p, m.lines, p.origin);
    int textFrames = 0;
    const auto frames = collected(m, 100);
    for (size_t i = 0; i < frames.size(); ++i) {
        auto got = frames[i];
        int text = -1;
        for (auto& e : got)
            if (std::get<0>(e) == c192 && std::get<1>(e) == static_cast<int>(K::TextMode)) {
                text = std::get<2>(e);
                std::get<2>(e) = 0;
            }
        check(text >= 0, tag + ": no TEXT access at line 192");
        textFrames += text == 1;
        if (!sameFrame(base, got, tag + " frame " + std::to_string(i))) return;
    }
    check(textFrames == p.hookK, tag + ": " + std::to_string(textFrames) + " TEXT frames in 100, want " +
                                     std::to_string(p.hookK));
}

// E4: the PAGE2 access at line 192 alternates every frame.
void checkPageAlt(Machine& m, const Pattern& p, const std::string& tag)
{
    const int c = 192 * 65 + p.kinds[static_cast<size_t>(p.vfirst)].acc[static_cast<size_t>(p.hookOp)].c;
    const auto base = expected(p, m.lines, p.origin);
    int prev = -1;
    int i = 0;
    for (auto got : collected(m, 12)) {
        int page = -1;
        for (auto& e : got)
            if (std::get<0>(e) == c && std::get<1>(e) == static_cast<int>(K::Page2)) {
                page = std::get<2>(e);
                std::get<2>(e) = 0;
            }
        check(page >= 0 && page != prev, tag + ": PAGE2 at line 192 does not alternate");
        prev = page;
        if (!sameFrame(base, got, tag + " frame " + std::to_string(i++))) return;
    }
}

// E5: lines 40-191 each set the page at hpos 20; the page-2 lines are 8
// consecutive ones (cyclic in 40-191) that move down 2 lines a frame.
void checkMovingBar(Machine& m, const Pattern& p, const std::string& tag)
{
    Pattern flat = p;
    for (int y = 40; y < 192; ++y) flat.lineKind[static_cast<size_t>(y)] = 0;   // all "page 1"
    const auto base = expected(flat, m.lines, p.origin);
    int prevTop = -1;
    int i = 0;
    for (auto got : collected(m, 160)) {
        std::vector<int> bar;
        for (auto& e : got)
            if (std::get<1>(e) == static_cast<int>(K::Page2) && std::get<0>(e) % 65 == 20 &&
                std::get<0>(e) / 65 >= 40 && std::get<0>(e) / 65 < 192 && std::get<2>(e) == 1) {
                bar.push_back(std::get<0>(e) / 65);
                std::get<2>(e) = 0;
            }
        bool ok = bar.size() == 8;
        int top = ok ? bar[0] : -1;
        if (ok) {
            // cyclic: the block may wrap from 191 to 40
            for (size_t j = 1; j < bar.size(); ++j)
                if (bar[j] != bar[j - 1] + 1) top = bar[j];
            for (int j = 0; j < 8; ++j) {
                const int want = 40 + (top - 40 + j) % 152;
                ok = ok && std::find(bar.begin(), bar.end(), want) != bar.end();
            }
            if (prevTop >= 0) ok = ok && top == 40 + (prevTop - 40 + 2) % 152;
        }
        if (!ok) {
            check(false, tag + ": the bar is not 8 lines moving 2 a frame (frame " + std::to_string(i) + ")");
            return;
        }
        prevTop = top;
        if (!sameFrame(base, got, tag + " frame " + std::to_string(i++))) return;
    }
}

// F1: the expectation from the live values in the status block.
void checkBench(Machine& m, const Pattern& p, const std::string& tag)
{
    const int h1 = m.ram(ST_H1), h2 = m.ram(ST_H2);
    int span = h2 - h1;
    if (span <= 0) span += 65;
    int origin = h1 - 9 - (span == 48 ? 1 : 0);
    check(m.ram(ST_O) == static_cast<uint8_t>(origin), tag + ": origin");
    Pattern q = p;
    q.kinds[0].acc = { { h1, m.ram(ST_S1) }, { h1 + span, m.ram(ST_S2) } };
    q.lineKind.assign(192, -1);
    const int L = m.ram(ST_L), N = m.ram(ST_N), P = m.ram(ST_P);
    for (int y = L; y < L + N && y < 192; y += P) q.lineKind[static_cast<size_t>(y)] = 0;
    const auto want = expected(q, m.lines, origin);
    int i = 0;
    for (const auto& got : collected(m, 4))
        if (!sameFrame(want, got, tag + " frame " + std::to_string(i++))) break;
}

// ── group G: the text band ───────────────────────────────────────────────
// The schedule a THIRD time (band_iie.s builds it, patterns.py documents
// it): a band of n TEXT lines ending at `bottom` - 1; a negative hpos is on
// the line above.
struct Band {
    int n = 0, m = 0, g = 0, t = 0, e = 0, k = 0;
    int bottom() const { return (m & M_LOW) ? 192 : 96; }
    int origin() const { return std::min(g, e) - 9; }
};
Band bandOf(const Pattern& p) { return { p.bn, p.bm, p.bg, p.bt, p.be, p.bk }; }
Band labBand(Machine& m)
{
    return { m.ram(LAB_N), m.ram(LAB_M) | M_LAB, static_cast<int8_t>(m.ram(LAB_G)), m.ram(LAB_T),
             static_cast<int8_t>(m.ram(LAB_E)), m.ram(LAB_K) };
}

std::vector<Ev> bandExpected(const Band& b, int lines)
{
    std::vector<Ev> out;
    const int frame = lines * 65;
    auto at = [&](int y, int h, uint8_t sw) { eventsOf(sw, ((y * 65 + h) % frame + frame) % frame, out); };
    if (b.n > 0) {
        const int first = b.bottom() - b.n;
        const int on = (b.m & M_BEFORE) ? b.g : b.t;
        for (int y = first; y < b.bottom(); ++y) {
            if (y == first) {
                if ((b.m & M_KEPT) && (b.m & M_BEFORE)) at(y, b.g, 0x51), at(y, b.t, 0x51);
                else if (b.m & M_KEPT) at(y, b.t, 0x51);
                else at(y, on, 0x51);
            } else if (b.m & M_KEPT) {
                at(y, b.g, 0x50), at(y, b.t, 0x51);
            }
        }
        if (b.bottom() < 192) at(b.bottom(), b.e, 0x50);
    }
    const uint8_t base[] = { 0x50, 0x52, 0x54, 0x57, 0x5F, static_cast<uint8_t>((b.m & M_COL80) ? 0x0D : 0x0C),
                             0x0E, 0x00 };
    for (int i = 0; i < 8; ++i) at(192, std::min(b.g, b.e) + 4 * i, base[i]);
    std::sort(out.begin(), out.end());
    return out;
}

// What the disk shows (ginfo, the status block) against ColourBurst.h on the
// frame the kernel made: the first band line's states, the rest's, the exit
// line's, the burst-less lines of the whole frame, the trap.
void checkBandNumbers(Machine& m, const Band& b, const std::vector<Ev>& frame, const std::string& tag,
                      bool rows)
{
    std::vector<pom2::TextEdge> edges;
    for (const auto& e : frame)
        if (std::get<1>(e) == static_cast<int>(K::TextMode))
            edges.push_back({ static_cast<uint64_t>(std::get<0>(e)), std::get<2>(e) == 1, false });
    bool text0 = false;
    for (const auto& e : edges)
        if (e.cycle >= 192u * 65u) text0 = e.text;
    const auto f = pom2::computeColourBurst(text0, edges.data(), edges.size(), m.lines);
    int nob = 0;
    for (int y = 0; y < m.lines; ++y) nob += f.lines[static_cast<size_t>(y)].states() == 0;
    int s1 = 0, sr = 0, sx = 0, trap = 0;
    if (b.n > 0) {
        const int first = b.bottom() - b.n;
        s1 = f.lines[static_cast<size_t>(first)].states();
        for (int y = first + 1; y < b.bottom(); ++y)
            if (f.lines[static_cast<size_t>(y)].states() != f.lines[static_cast<size_t>(first + 1)].states())
                check(false, tag + ": the band's lines after the first differ");
        sr = b.n >= 2 ? f.lines[static_cast<size_t>(first + 1)].states() : 0;
        sx = f.lines[static_cast<size_t>(b.bottom())].states();
        trap = f.lines[static_cast<size_t>(b.n >= 2 ? first + 1 : first)].trap ? 1 : 0;
    }
    auto num = [&](uint16_t a, int want, const char* what) {
        check(m.ram(a) == want, tag + ": the disk computes " + what + " = " + std::to_string(m.ram(a)) +
                                    ", ColourBurst.h " + std::to_string(want));
    };
    num(C_NOB, nob, "no-burst lines");
    num(C_S1, s1, "first line states");
    num(C_SR, sr, "rest states");
    num(C_SX, sx, "exit states");
    num(C_TRAP, trap, "trap in");
    // ... and the same numbers in the rows under the picture (a fixed
    // screen; the lab's panel holds its settings, its numbers are above)
    if (!rows) return;
    auto row = [&](int r) {
        std::string out;
        const int len = m.ram(static_cast<uint16_t>(GINFO + 40 * r));
        for (int i = 0; i < len; ++i) out += static_cast<char>(m.ram(static_cast<uint16_t>(GINFO + 40 * r + 1 + i)));
        return out;
    };
    char want0[48], want1[48];
    std::snprintf(want0, sizeof want0, "NO BURST %02d %s", nob, (nob & 1) ? "ODD" : "EVEN");
    check(row(0).find("COMPUTED") == 0 && row(0).find(want0) != std::string::npos,
          tag + ": row 0 '" + row(0) + "' lacks '" + want0 + "'");
    if (b.n > 0) {
        std::snprintf(want1, sizeof want1, "STATES 1ST %d REST %c EXIT %d TRAP %s", s1,
                      b.n >= 2 ? static_cast<char>('0' + sr) : '-', sx, trap ? "IN" : "OUT");
        check(row(1).find(want1) == 0, tag + ": row 1 '" + row(1) + "', want '" + want1 + "'");
    }
}

void checkBand(Machine& m, const Band& b, const std::string& tag, int nframes = 6)
{
    check(m.ram(ST_O) == static_cast<uint8_t>(b.origin()), tag + ": origin " + std::to_string(int8_t(m.ram(ST_O))) +
                                                               ", want " + std::to_string(b.origin()));
    const auto want = bandExpected(b, m.lines);
    int i = 0;
    const auto frames = collected(m, nframes);
    for (const auto& got : frames)
        if (!sameFrame(want, got, tag + " frame " + std::to_string(i++))) return;
    if (!frames.empty() && m.ram(Q_ON) == 0) checkBandNumbers(m, b, frames.back(), tag, (b.m & M_LAB) == 0);
}

// One key, then the kernel's restart (a new generation).
bool keyKernel(Machine& m, uint8_t k, const std::string& tag)
{
    const uint8_t gen = m.ram(ST_GEN);
    m.key(k);
    return waitKernel(m, -1, gen, tag);
}

// G1's keys: each changes one value of the lab, the kernel follows.
void checkLab(Machine& m, int g1, const std::string& n)
{
    {
        const uint8_t gen = m.ram(ST_GEN);
        m.key('G');
        if (!waitKernel(m, g1, gen, n + " G")) return;
    }
    struct Step { uint8_t key; int n, mode, g, t, e, k, fld; };
    const int B = M_BEFORE, KP = M_KEPT;
    const Step steps[] = {
        { '+', 14, B, 2, 19, 2, 0, 0 },   { '>', 22, B, 2, 19, 2, 0, 0 },
        { '<', 14, B, 2, 19, 2, 0, 0 },   { '<', 6, B, 2, 19, 2, 0, 0 },
        { '<', 58, B, 2, 19, 2, 0, 0 },   { '-', 57, B, 2, 19, 2, 0, 0 },
        { 0x0A, 57, B, 2, 19, 2, 0, 1 },  { '+', 57, B | KP, 2, 19, 2, 0, 1 },
        { 0x0A, 57, B | KP, 2, 19, 2, 0, 2 }, { '>', 57, B | KP, 10, 19, 2, 0, 2 },
        { '>', 57, B | KP, -1, 19, 2, 0, 2 }, { '+', 57, B | KP, 0, 19, 2, 0, 2 },
        { '-', 57, B | KP, -1, 19, 2, 0, 2 }, { '-', 57, B | KP, -2, 19, 2, 0, 2 },
        { '-', 57, B | KP, 16, 20, 2, 0, 2 },   // wraps; t follows to g + 4
        { 0x0A, 57, B | KP, 16, 20, 2, 0, 3 }, { '-', 57, B | KP, 15, 19, 2, 0, 3 },   // g follows to t - 4
        { '<', 57, B | KP, 15, 22, 2, 0, 3 },   // 19 - 8 = 11 wraps to 22
        { 0x0A, 57, B | KP, 15, 22, 2, 0, 4 }, { '<', 57, B | KP, 15, 22, 13, 0, 4 },
        { 0x0A, 57, B | KP, 15, 22, 13, 0, 5 }, { '+', 57, KP, 15, 22, 13, 0, 5 },
        { 0x0A, 57, KP, 15, 22, 13, 0, 6 }, { '>', 57, KP, 15, 22, 13, 8, 6 },
        { '>', 57, KP, 15, 22, 13, 16, 6 }, { '+', 57, KP, 15, 22, 13, 0, 6 },
        { '-', 57, KP, 15, 22, 13, 16, 6 },
        { 'S', 57, KP, 2, 19, 2, 16, 6 },      // A
        { 'S', 57, KP, 10, 19, 2, 16, 6 },     // B
        { 0x09, 57, KP, 2, 19, 2, 16, 6 },     // TAB: A again
        { 0x0B, 57, KP, 2, 19, 2, 16, 5 },     { '+', 57, KP | B, 2, 19, 2, 16, 5 },
        { 0x0B, 57, KP | B, 2, 19, 2, 16, 4 }, { 0x0B, 57, KP | B, 2, 19, 2, 16, 3 },
        { 0x0B, 57, KP | B, 2, 19, 2, 16, 2 }, { 0x0B, 57, KP | B, 2, 19, 2, 16, 1 },
        { '-', 57, B, 2, 19, 2, 16, 1 },       // FULL again
        { 0x0B, 57, B, 2, 19, 2, 16, 0 },      { '<', 49, B, 2, 19, 2, 16, 0 },
    };
    for (const auto& s : steps) {
        const std::string tag = n + " G1 key " + std::to_string(s.key);
        if (!keyKernel(m, s.key, tag)) return;
        const Band b = labBand(m);
        if (b.n != s.n || (b.m & 0x0F) != s.mode || b.g != s.g || b.t != s.t || b.e != s.e || b.k != s.k ||
            m.ram(LAB_FLD) != s.fld) {
            check(false, tag + ": the lab holds n " + std::to_string(b.n) + " mode " + std::to_string(b.m) +
                             " g " + std::to_string(b.g) + " t " + std::to_string(b.t) + " e " +
                             std::to_string(b.e) + " k " + std::to_string(b.k) + " field " +
                             std::to_string(m.ram(LAB_FLD)));
            return;
        }
        checkBand(m, b, tag, 2);
        if (failures) return;
    }
    // The film: R starts it at n = 1 and steps n every 100 frames (PAL) or
    // 120 (NTSC), the kernel restarted at each step; H holds it; R stops it.
    if (!keyKernel(m, 'R', n + " film")) return;
    check(m.ram(FILM) == 1 && m.ram(LAB_N) == 1, n + ": R does not start the film at n = 1");
    checkBand(m, labBand(m), n + " film n=1", 2);
    const int period = m.lines == 312 ? 100 : 120;
    for (int want = 2; want <= 3; ++want) {
        const uint8_t gen = m.ram(ST_GEN);
        int frames = 0;
        while (m.ram(ST_GEN) == gen && frames < 3 * period) m.runFrames(1), ++frames;
        check(frames > period - 30 && frames <= period + 10,
              n + ": the film stepped after " + std::to_string(frames) + " frames");
        check(m.ram(LAB_N) == want, n + ": the film's n is " + std::to_string(m.ram(LAB_N)));
        waitKernel(m, -1, static_cast<uint8_t>(m.ram(ST_GEN) - 1), n + " film step");
        checkBand(m, labBand(m), n + " film n=" + std::to_string(want), 2);
    }
    if (!keyKernel(m, 'H', n + " hold")) return;
    check(m.ram(FILM) == 2, n + ": H does not hold the film");
    const int held = m.ram(LAB_N);
    m.runFrames(3 * period);
    check(m.ram(LAB_N) == held, n + ": the held film moved");
    if (!keyKernel(m, 'R', n + " film off")) return;
    check(m.ram(FILM) == 0, n + ": R does not stop the film");
    // ? the help page (text, a list page); any key back to the lab as it was
    const int labN = m.ram(LAB_N);
    m.key('?');
    for (int i = 0; i < 100 && m.ram(INLIST) != 5; ++i) m.runFrames(1);
    check(m.ram(INLIST) == 5, n + ": ? does not show the lab's help");
    if (!keyKernel(m, ' ', n + " back from the help")) return;
    check(m.ram(INLIST) == 0 && m.ram(ST_CUR) == g1 && m.ram(LAB_N) == labN,
          n + ": a key on the help page does not go back to the lab as it was");
}

// ── the quick test ───────────────────────────────────────────────────────
constexpr int kQuickN = 15;   // G2..G16: patterns.py QUICK
int keysPressed = 0;        // the last drive's keys, the monitor's included
double quickSeconds = 0.0;  // and its emulated time, monitor key to result
const char kAlphabet[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";

/// The code's answers (format version 3: a colour screen's byte packs WHERE
/// and WHAT), or false when a check fails or the version is not 3.
bool decodeCode(const std::string& code, const std::vector<bool>& fringe, std::vector<int>& answers,
                int machine[4])
{
    std::vector<int> v;
    for (char c : code) {
        if (c == '-') continue;
        const char* at = std::strchr(kAlphabet, c);
        if (!at || !c) return false;
        v.push_back(static_cast<int>(at - kAlphabet));
    }
    if (v.size() != 30) return false;
    std::vector<int> bits;
    for (int grp = 0; grp < 6; ++grp) {
        const int* g = &v[static_cast<size_t>(5 * grp)];
        if ((g[0] + 3 * g[1] + 5 * g[2] + 7 * g[3] + 9 * grp + 1) % 32 != g[4]) return false;
        for (int i = 0; i < 4; ++i)
            for (int b = 4; b >= 0; --b) bits.push_back((g[i] >> b) & 1);
    }
    size_t pos = 0;
    auto take = [&](int n) {
        int r = 0;
        for (int i = 0; i < n; ++i) r = (r << 1) | bits[pos++];
        return r;
    };
    if (take(3) != 3) return false;
    for (int i = 0; i < 4; ++i) machine[i] = take(1);
    answers.assign(1, take(2));
    for (bool f : fringe) answers.push_back(take(f ? 3 : 8));
    return true;
}

// The packed colour byte -> what the disk stores: WHERE (0-59 the marker,
// 60 colour, 61 below, 62 whole, 63 not sure, 64 not answered) and WHAT.
void unpackColour(int v, int& where, int& what)
{
    what = 3;
    if (v < 240) where = v >> 2, what = v & 3;
    else if (v < 244) where = 61, what = v - 240;
    else if (v < 248) where = 62, what = v - 244;
    else where = v == 248 ? 60 : v == 249 ? 63 : 64;
}

// The code as the result page DRAWS it: two rows of 17 characters, each a
// 3x5 pixel glyph of 4 dots x 4 lines from byte 3 (band_iie.s bigchar), read
// back from hi-res page 1 against the glyphs of patterns.py's font.
std::string codeFromScreen(Machine& m)
{
    static const struct { char c; int rows; } glyphs[] = {
        {'2', 071747}, {'3', 071717}, {'4', 055711}, {'5', 074717}, {'6', 074757}, {'7', 071122}, {'8', 075757},
        {'9', 075717}, {'A', 025755}, {'B', 065656}, {'C', 034443}, {'D', 065556}, {'E', 074647}, {'F', 074644},
        {'G', 034553}, {'H', 055755}, {'J', 011152}, {'K', 055655}, {'L', 044447}, {'M', 057755}, {'N', 065555},
        {'P', 065644}, {'Q', 025563}, {'R', 065655}, {'S', 034216}, {'T', 072222}, {'U', 055557}, {'V', 055552},
        {'W', 055775}, {'X', 055255}, {'Y', 055222}, {'Z', 071247}, {'-', 0700},
    };
    auto hgr = [&](int y, int x) {
        const int a = 0x2000 + (y & 7) * 0x400 + ((y >> 3) & 7) * 0x80 + (y >> 6) * 0x28 + x;
        return m.ram(static_cast<uint16_t>(a));
    };
    std::string out;
    for (int row = 0; row < 2; ++row) {
        if (row) out += '-';
        for (int i = 0; i < 17; ++i) {
            const int x = 3 + 2 * i;
            int rows = 0;
            for (int j = 0; j < 5; ++j) {
                const int y = (row ? 37 : 13) + 4 * j + 1;
                const int b0 = hgr(y, x), b1 = hgr(y, x + 1);
                rows = rows * 8 + ((b0 & 0x01) ? 4 : 0) + ((b0 & 0x10) ? 2 : 0) + ((b1 & 0x02) ? 1 : 0);
            }
            char c = '?';
            for (const auto& g : glyphs)
                if (g.rows == rows) c = g.c;
            out += c;
        }
    }
    return out;
}

/// Types the answers (answers[0] = the monitor, then one per screen) into
/// the quick test from the contents page; returns the code on the result
/// page. A colour-back line moves the marker with + - < > and RETURN.
std::string driveQuick(Machine& m, const Payload& pay, int gFirst, const std::vector<int>& answers,
                       const std::string& n)
{
    auto waitList = [&](int inlist) {
        for (int i = 0; i < 300 && m.ram(INLIST) != inlist; ++i) m.runFrames(1);
        m.runFrames(4);
        return m.ram(INLIST) == inlist;
    };
    m.key('Q');
    if (!waitList(4)) { check(false, n + ": Q does not open the monitor page"); return {}; }
    m.key(static_cast<uint8_t>("JPO "[answers[0]]));
    const uint64_t t0 = m.mem.getCycleCounter();
    keysPressed = 2;
    const int count = static_cast<int>(answers.size()) - 1;
    // The keys for screen q, once its kernel runs.
    auto answer = [&](int q) {
        const std::string tag = n + " quick " + std::to_string(q);
        const Pattern& p = pay.patterns[static_cast<size_t>(gFirst + q)];
        const int a = answers[static_cast<size_t>(q)];
        const bool fr = (p.bm & M_FRINGE) != 0;
        ++keysPressed;
        if (fr) {
            m.key(a <= 2 ? static_cast<uint8_t>('0' + a) : a == 3 ? '?' : ' ');
            return true;
        }
        int where = 0, what = 0;
        unpackColour(a, where, what);
        if (where >= 60 && where != 61 && where != 62) {
            m.key(where == 60 ? '0' : where == 63 ? '?' : ' ');
            return true;
        }
        if (where == 61 || where == 62) {
            if (!keyKernel(m, where == 61 ? '2' : '3', tag + " where")) return false;
        } else {
            // the marker: '1', then steps from where it starts to 96 + where
            if (!keyKernel(m, '1', tag + " marker")) return false;
            check(m.ram(Q_MODE) == 1, tag + ": '1' does not show the marker");
            int mark = m.ram(Q_MARK);
            const int target = 96 + where;
            while (mark != target) {
                const int d = target - mark;
                const uint8_t k = d >= 8 ? '>' : d <= -8 ? '<' : d > 0 ? '+' : '-';
                ++keysPressed;
                if (!keyKernel(m, k, tag + " marker step")) return false;
                const int moved = m.ram(Q_MARK) - mark;
                const int want = k == '>' ? 8 : k == '<' ? -8 : k == '+' ? 1 : -1;
                if (moved != want) {
                    check(false, tag + ": the marker moved " + std::to_string(moved));
                    return false;
                }
                mark = m.ram(Q_MARK);
            }
            checkBand(m, bandOf(p), tag + " with the marker", 2);
            // One white scanline on the marker's line and nowhere else beside
            // the bars (a thick block left the tester asking which of its
            // edges counted): bytes 36-38, and down to line 127 bytes 4 and
            // 35 too, against the bars (then the blocks are there).
            for (int y = 96; y < 156; ++y)
                for (const int x : { 4, 35, 36, 37, 38 }) {
                    if (x < 36 && y >= 128) continue;
                    const int at = 0x2000 + (y & 7) * 0x400 + ((y >> 3) & 7) * 0x80 + (y >> 6) * 0x28 + x;
                    const int lit = y == target ? 0x7F : 0x00;
                    if (m.ram(at) != lit) {
                        check(false, tag + ": the marker's picture at line " + std::to_string(y));
                        return false;
                    }
                }
            ++keysPressed;
            if (!keyKernel(m, 0x0D, tag + " marker taken")) return false;
        }
        check(m.ram(Q_MODE) == 2, tag + ": no WHAT question");
        ++keysPressed;
        m.key(static_cast<uint8_t>("GHB?"[what]));
        return true;
    };
    for (int q = 1; q <= count; ++q) {
        const std::string tag = n + " quick " + std::to_string(q);
        if (!waitKernel(m, gFirst + q, static_cast<uint8_t>(m.ram(ST_GEN)), tag)) return {};
        check(m.ram(Q_IDX) == q && m.ram(Q_ON) == 1, tag + ": not on its screen");
        checkBand(m, bandOf(pay.patterns[static_cast<size_t>(gFirst + q)]), tag, 2);
        if (q == 3) {   // DEL goes back a screen; answer it again, then on
            m.key(0x7F);
            if (!waitKernel(m, gFirst + 2, static_cast<uint8_t>(m.ram(ST_GEN)), tag + " back")) return {};
            check(m.ram(Q_IDX) == 2, tag + ": DEL does not go back");
            if (!answer(2)) return {};
            if (!waitKernel(m, gFirst + 3, static_cast<uint8_t>(m.ram(ST_GEN)), tag + " again")) return {};
        }
        if (!answer(q)) return {};
        // A key typed while the next picture is drawn is DROPPED (an answer
        // counts only once its picture is up): 3 frames after an answer, in
        // the middle of the redraw, a stray '0'; the next screen must still
        // be waiting for its own answer once it is up.
        const auto oneKey = [&](int k) {
            if (k > count) return false;
            const bool fr = (pay.patterns[static_cast<size_t>(gFirst + k)].bm & M_FRINGE) != 0;
            int where = answers[static_cast<size_t>(k)], what = 0;
            if (!fr) unpackColour(answers[static_cast<size_t>(k)], where, what);
            return fr || (where >= 60 && where != 61 && where != 62);
        };
        if (oneKey(q) && q + 1 <= count && q + 1 != 3) {
            const uint8_t gen = m.ram(ST_GEN);
            m.runFrames(3);
            check(m.ram(ST_RUN) == 0, tag + ": the next picture is not being drawn");
            m.key('0');
            if (!waitKernel(m, gFirst + q + 1, gen, tag + " early key")) return {};
            m.runFrames(20);
            check(m.ram(Q_IDX) == q + 1 && m.ram(Q_ON) == 1,
                  tag + ": a key typed during the redraw answered the next screen unseen");
            ++q;
            checkBand(m, bandOf(pay.patterns[static_cast<size_t>(gFirst + q)]), tag + " after the early key", 2);
            if (!answer(q)) return {};
        }
    }
    if (!waitList(3)) { check(false, n + ": no result page"); return {}; }
    m.runFrames(60);   // the page is drawn after inlist is set
    quickSeconds = static_cast<double>(m.mem.getCycleCounter() - t0) / (m.lines == 312 ? 1015625.0 : 1022727.0);
    const std::string code = codeFromScreen(m);   // as drawn, big, on the result page
    std::string kept;                               // and as kept in memory
    for (int c = 0; c < 35; ++c) kept += static_cast<char>(m.ram(static_cast<uint16_t>(CODEBUF + 1 + c)));
    check(code == kept, n + ": the code drawn '" + code + "' is not the code kept '" + kept + "'");
    check(m.ram(Q_ANS) == answers[0], n + ": the monitor stored");
    for (size_t q = 1; q < answers.size(); ++q) {
        const bool fr = (pay.patterns[static_cast<size_t>(gFirst) + q].bm & M_FRINGE) != 0;
        int where = answers[q], what = -1;
        if (!fr) unpackColour(answers[q], where, what);
        const int gotWhere = m.ram(static_cast<uint16_t>(Q_ANS + q)), gotWhat = m.ram(static_cast<uint16_t>(Q_WHAT + q));
        if (gotWhere != where || (what >= 0 && (where < 60 || where == 61 || where == 62) && gotWhat != what))
            check(false, n + ": answer " + std::to_string(q) + " stored as " + std::to_string(gotWhere) + "/" +
                             std::to_string(gotWhat));
    }
    return code;
}

pom2::calib::BandScreen screenOf(const Pattern& p)
{
    pom2::calib::BandScreen s;
    s.n = p.bn, s.kept = (p.bm & M_KEPT) != 0, s.g = p.bg, s.t = p.bt, s.e = p.be;
    s.entryBefore = (p.bm & M_BEFORE) != 0, s.k = p.bk, s.fringe = (p.bm & M_FRINGE) != 0;
    s.bottom = (p.bm & M_LOW) ? 192 : 96;
    return s;
}

/// The answers a monitor following POM2's model gives, typed as a tester would.
std::vector<int> modelAnswers(const Payload& pay, int gFirst, int quickN, pom2::calib::Model model, int monitor)
{
    std::vector<int> a{ monitor };
    for (int q = 1; q <= quickN; ++q)
        a.push_back(pom2::calib::predictAnswer(screenOf(pay.patterns[static_cast<size_t>(gFirst + q)]), model));
    return a;
}

std::string checkQuick(Machine& m, const Payload& pay, int gFirst, const std::vector<int>& answers,
                       const std::string& n)
{
    const std::string code = driveQuick(m, pay, gFirst, answers, n);
    if (code.empty()) return code;
    std::printf("%s: quick test in %d keys, %.0f s of machine time; code %s\n", n.c_str(), keysPressed,
                quickSeconds, code.c_str());
    std::vector<bool> fringe;
    for (size_t q = 1; q < answers.size(); ++q)
        fringe.push_back((pay.patterns[static_cast<size_t>(gFirst) + q].bm & M_FRINGE) != 0);
    std::vector<int> got;
    int machine[4] = {};
    check(decodeCode(code, fringe, got, machine), n + ": the code '" + code + "' does not decode");
    check(got == answers, n + ": the code '" + code + "' does not carry the answers typed");
    check(machine[0] == m.ram(ST_STD) && machine[1] == m.ram(ST_CPU) && machine[2] == m.ram(ST_AUX),
          n + ": the code's machine bits");
    // one symbol changed: a check fails
    std::string bad = code;
    bad[1] = bad[1] == 'A' ? 'B' : 'A';
    std::vector<int> ignored;
    check(!decodeCode(bad, fringe, ignored, machine), n + ": a changed symbol passes its check");
    return code;
}

// Boots the disk to its start page; nullptr after a failure.
std::unique_ptr<Machine> boot(const Config& cfg, const std::string& disk)
{
    const std::string rom = findFile(cfg.rom);
    if (rom.empty()) {
        std::printf("SKIP: %s (no %s)\n", cfg.name, cfg.rom);
        std::exit(77);
    }
    auto m = std::make_unique<Machine>();
    m->mem.clearRam();
    m->mem.resetSoftSwitches();
    m->mem.setIIEMode(true);
    m->oneK.badProbe = cfg.badProbe;
    if (cfg.card1K || cfg.badProbe) m->mem.setAuxSlotPort(&m->oneK);
    m->mem.setVideoStandard(cfg.std);
    m->lines = cfg.std == VideoStandard::PAL ? 312 : 262;
    m->frameCycles = static_cast<uint64_t>(m->lines) * 65;
    if (!m->mem.loadAppleIIRom(rom.c_str(), false)) {
        check(false, std::string(cfg.name) + ": cannot load " + rom);
        return nullptr;
    }
    m->cpu = std::make_unique<M6502>(&m->mem);
    m->mem.setCpu(m->cpu.get());
    auto d2 = std::make_unique<DiskIICard>();   // POM2's own boot PROM
    d2->setWriteBackEnabled(false);
    if (!d2->insertDisk(disk)) {
        check(false, std::string(cfg.name) + ": insertDisk");
        return nullptr;
    }
    m->card = d2.get();
    m->mem.slotBus().plug(6, std::move(d2));
    m->cpu->setCpuMode(cfg.cpu);
    m->cpu->hardReset();
    m->mem.slotBus().reset();

    // Boot to the start page (within 10 s of emulated time).
    int frames = 0;
    for (; frames < 1500 && !(m->ram(INLIST) == 2 && m->cpu->getProgramCounter() >= kEntry); ++frames)
        m->runFrames(1);
    const std::string n = cfg.name;
    check(m->ram(INLIST) == 2, n + ": the start page never came");
    const int perSecond = cfg.std == VideoStandard::PAL ? 50 : 60;
    check(frames < 10 * perSecond, n + ": the boot took " + std::to_string(frames) + " frames");
    check(m->ram(ST_STD) == (cfg.std == VideoStandard::PAL ? 0 : 1), n + ": wrong standard found");
    check(m->ram(ST_CPU) == (cfg.cpu == M6502::CpuMode::CMOS ? 1 : 0), n + ": wrong CPU found");
    const bool accepted = !cfg.card1K && (!cfg.badProbe || cfg.badProbe == 1);
    check(m->ram(ST_AUX) == accepted,
          n + (cfg.card1K ? ": a 1K card taken for 64K" : ": no aux memory found"));
    // The five bytes behind that answer, shown by the disk when it is no.
    static constexpr uint8_t k64K[5] = { 0xA5, 0x5A, 0xC3, 0x3C, 0x00 };
    static constexpr uint8_t k1K[5]  = { 0x5A, 0x5A, 0x3C, 0x3C, 0x00 };
    for (int i = 0; i < 5; ++i) {
        const uint8_t got = m->ram(static_cast<uint16_t>(AUX_RD + i));
        const uint8_t want = cfg.card1K ? k1K[i] : (cfg.badProbe && !i ? 0 : k64K[i]);
        check(got == want, n + ": aux test byte " + std::to_string(i));
    }
    // The failed first reading survives a retry, even after recovery.
    m->runFrames(10);   // INLIST is set before the page is written
    std::string row;
    for (int x = 0; x < 15; ++x) row += static_cast<char>(m->ram(static_cast<uint16_t>(0x0500 + x)) & 0x7F);
    check(row == (cfg.card1K ? " AUX 5A5A3C3C00" : cfg.badProbe ? " AUX 005AC33C00" :
                   std::string(15, ' ')), n + ": row 2 reads '" + row + "'");
    if (cfg.badProbe) {
        std::string suffix;
        for (int x = 15; x < 24; ++x) suffix += char(m->ram(uint16_t(0x0500 + x)) & 0x7F);
        check(suffix == (accepted ? " RETRY OK" : "         "), n + ": retry message " + suffix);
        check(m->oneK.probe == ((cfg.badProbe & 2) ? 2 : 3), n + ": wrong retry count");
    }
    // No answer before the quick test: R, the result page, works from here.
    check(m->ram(Q_ANS) == 3, n + ": a monitor is named before the test");
    for (int i = 1; i <= kQuickN; ++i) {
        const uint8_t a = m->ram(static_cast<uint16_t>(Q_ANS + i));
        check(a == 64 || a == 4, n + ": screen " + std::to_string(i) + " has an answer before the test");
    }
    if (failures) return nullptr;
    m->bootFrames = frames;
    return m;
}

int indexOfId(const Payload& pay, const std::string& id)
{
    for (size_t i = 0; i < pay.patterns.size(); ++i)
        if (pay.patterns[i].id == id) return static_cast<int>(i);
    return -1;
}

void runConfig(const Config& cfg, const Payload& pay, const std::string& disk)
{
    auto m = boot(cfg, disk);
    if (!m) return;
    const std::string n = cfg.name;
    std::printf("%s: start page after %d frames\n", cfg.name, m->bootFrames);
    // ESC: the contents page, A1 selected.
    m->key(0x1B);
    for (int i = 0; i < 100 && m->ram(INLIST) != 1; ++i) m->runFrames(1);
    check(m->ram(INLIST) == 1 && m->ram(ST_CUR) == 0, n + ": ESC on the start page does not list A-F");

    // SPACE on the contents page shows the current pattern (A1), then each
    // SPACE the next one.
    for (size_t i = 0; i < pay.patterns.size(); ++i) {
        const Pattern& p = pay.patterns[i];
        const std::string tag = n + " " + p.id;
        const uint8_t gen = m->ram(ST_GEN);
        m->key(' ');
        if (!waitKernel(*m, static_cast<int>(i), gen, tag)) return;
        if (p.hook == 1) checkTextFrames(*m, p, tag);
        else if (p.hook == 2) checkPageAlt(*m, p, tag);
        else if (p.hook == 3) checkMovingBar(*m, p, tag);
        else if (p.flags & 8) checkBench(*m, p, tag);
        else if (p.band) checkBand(*m, (p.bm & M_LAB) ? labBand(*m) : bandOf(p), tag);
        else checkFixed(*m, p, tag);
        if (failures > 20) return;
    }

    // The bench's keys: down = H1, '+' = 12; down = S2, '+' = $51 -> $52;
    // down = H2, '>' = 18 + 8 = 26; down = L, '<' = 56; then N, P.
    const int f1 = indexOfId(pay, "F1");
    const Pattern& bench = pay.patterns[static_cast<size_t>(f1)];
    {
        const uint8_t gen = m->ram(ST_GEN);
        m->key('F');
        if (!waitKernel(*m, f1, gen, n + " F")) return;
    }
    struct Step { uint8_t key; uint16_t addr; int want; };
    const Step steps[] = {
        { 0x0A, ST_FLD, 1 }, { '+', ST_H1, 12 }, { 0x0A, ST_FLD, 2 }, { '+', ST_S2, 0x51 },
        { 0x0A, ST_FLD, 3 }, { '>', ST_H2, 26 }, { 0x0A, ST_FLD, 4 }, { '<', ST_L, 56 },
        { 0x0A, ST_FLD, 5 }, { '+', ST_N, 9 }, { 0x0A, ST_FLD, 6 }, { '+', ST_P, 2 },
        { 0x0B, ST_FLD, 5 }, { 0x0B, ST_FLD, 4 }, { 0x0B, ST_FLD, 3 },
        { '-', ST_H2, 25 },  // span 13
        { 0x0B, ST_FLD, 2 }, { 0x0B, ST_FLD, 1 }, { '<', ST_H1, 4 },   // span 21
        { '<', ST_H1, 61 },  // 4 - 8 = -4 -> 61, span 29 (S2 on the next line)
    };
    for (const auto& s : steps) {
        const uint8_t gen = m->ram(ST_GEN);
        m->key(s.key);
        if (!waitKernel(*m, f1, gen, n + " bench key")) return;
        check(m->ram(s.addr) == s.want, n + ": bench key " + std::to_string(s.key) + " gives " +
                                            std::to_string(m->ram(s.addr)) + ", want " + std::to_string(s.want));
        checkBench(*m, bench, n + " F1 after key " + std::to_string(s.key));
    }

    // Navigation: "C" "1" "4" = C14; RETURN (help) keeps the timing; ESC lists.
    auto indexOf = [&](const std::string& id) { return indexOfId(pay, id); };
    // Typed at a normal pace (four frames apart, no wait for any picture):
    // "B" "1" "4" is B14, not B4 — the disk waits for a second digit.
    for (const char k : { 'B', '1', '4' }) {
        m->key(static_cast<uint8_t>(k));
        m->runFrames(4);
    }
    waitKernel(*m, -2, static_cast<uint8_t>(m->ram(ST_GEN)), "nav B14");
    check(m->ram(ST_CUR) == indexOf("B14"), n + ": B 1 4 typed at a normal pace does not reach B14");
    for (const char* seq : { "C", "1", "4" }) {
        const uint8_t gen = m->ram(ST_GEN);
        m->key(static_cast<uint8_t>(seq[0]));
        waitKernel(*m, -2, gen, "nav");   // any index; we look below
    }
    check(m->ram(ST_CUR) == indexOf("C14"), n + ": C 1 4 does not reach C14");
    {
        const uint8_t gen = m->ram(ST_GEN);
        m->key(0x0D);
        for (int i = 0; i < 200 && m->ram(ST_GEN) == gen; ++i) m->runFrames(1);
        m->runFrames(14);
        checkFixed(*m, pay.patterns[static_cast<size_t>(indexOf("C14"))], n + " C14 with help");
    }
    m->key(0x0D);   // help off again
    m->runFrames(60);
    m->key(0x1B);
    m->runFrames(30);
    check(m->ram(INLIST) == 1, n + ": ESC does not open the contents page");

    // Group G: "G" "1" "6" = G16; TAB flips the contents pages; the lab.
    const int g1 = indexOf("G1");
    for (const char* seq : { "G", "1", "6" }) {
        const uint8_t gen = m->ram(ST_GEN);
        m->key(static_cast<uint8_t>(seq[0]));
        waitKernel(*m, -2, gen, "nav G");
    }
    check(m->ram(ST_CUR) == indexOf("G16"), n + ": G 1 6 does not reach G16");
    m->key(0x1B);
    m->runFrames(30);
    check(m->ram(INLIST) == 1 && m->ram(ST_CUR) == indexOf("G16"), n + ": ESC on G16: not its contents page");
    m->key(0x09);
    m->runFrames(30);
    check(m->ram(INLIST) == 1 && m->ram(ST_CUR) == 0, n + ": TAB does not go to page 1");
    m->key(0x09);
    m->runFrames(30);
    check(m->ram(INLIST) == 1 && m->ram(ST_CUR) == g1, n + ": TAB does not go to page 2");
    checkLab(*m, g1, n);
    if (failures) return;
    m->key(0x1B);
    m->runFrames(30);

    // The quick test, typed: every kind of answer once (a marker line, a
    // skip, "not sure", each fringe grade), then as POM2's JVC model and the
    // Philips model would answer (PAL); the code decoded here each time.
    const int quickN = kQuickN;
    std::vector<int> typed{ 2 };
    for (int q = 1; q <= quickN; ++q) {
        const bool fr = (pay.patterns[static_cast<size_t>(g1 + q)].bm & M_FRINGE) != 0;
        // colour; marker 107 grey; whole hues; below both; colour; not sure;
        // not answered; marker 96 not sure; marker 155 both; below grey; ...
        static const int colour[] = { 248, 44, 245, 242, 248, 249, 250, 3, 238, 240, 247, 248 };
        static const int fringeA[] = { 1, 2, 3 };
        typed.push_back(fr ? fringeA[(q - 1) % 3] : colour[(q - 1) % 12]);
    }
    const std::string english = checkQuick(*m, pay, g1, typed, n + " typed");
    if (failures) return;
    // In French (V on the start page, reached from the monitor page with
    // DEL): the same answers give the same code.
    m->key(0x1B);
    m->runFrames(30);
    m->key('Q');
    m->runFrames(60);
    m->key(0x7F);
    m->runFrames(60);
    check(m->ram(INLIST) == 2, n + ": DEL on the monitor page does not go back to the start page");
    m->key('V');
    m->runFrames(60);
    check(m->ram(LANG) == 2 && m->ram(INLIST) == 2, n + ": V does not switch to French");
    m->key(0x1B);
    m->runFrames(30);
    const std::string french = checkQuick(*m, pay, g1, typed, n + " typed, French");
    check(french == english, n + ": the French code '" + french + "' is not the English one");
    if (failures) return;
    // Back from the result page: the last question, its answers kept; DEL the
    // one before; ESC there: the result page again, and back to that question.
    const int g16 = indexOf("G16");
    auto press = [&](uint8_t k, int frames) { m->key(k); m->runFrames(frames); };
    const uint8_t a15 = m->ram(static_cast<uint16_t>(Q_ANS + 15));
    press(0x08, 120);
    check(m->ram(ST_CUR) == g16 && m->ram(Q_IDX) == 15, n + ": back from the result page is not the last question");
    press(0x7F, 120);
    check(m->ram(ST_CUR) == g16 - 1 && m->ram(Q_IDX) == 14, n + ": DEL does not go one question back");
    press(0x1B, 60);
    check(m->ram(INLIST) == 3, n + ": ESC in the quick test does not show the result page");
    press(0x08, 120);
    check(m->ram(ST_CUR) == g16 - 1 && m->ram(Q_IDX) == 14, n + ": the quick test does not resume where ESC left it");
    check(m->ram(static_cast<uint16_t>(Q_ANS + 15)) == a15, n + ": ESC lost an answer");
    press(0x1B, 60);
    // the result page: ESC lists group G; Q starts again
    m->key(0x1B);
    m->runFrames(30);
    check(m->ram(INLIST) == 1 && m->ram(ST_CUR) == g1, n + ": ESC on the result page");
    if (m->lines == 312) {
        checkQuick(*m, pay, g1, modelAnswers(pay, g1, quickN, pom2::calib::Model::Jvc, 0), n + " JVC model");
        m->key(0x1B);
        m->runFrames(30);
        checkQuick(*m, pay, g1, modelAnswers(pay, g1, quickN, pom2::calib::Model::Philips, 1), n + " Philips model");
    } else {
        checkQuick(*m, pay, g1, modelAnswers(pay, g1, quickN, pom2::calib::Model::Ntsc, 2), n + " NTSC model");
    }

    // Never a write: the image is not dirty and its file is unchanged.
    check(!m->card->driveImage(0).hasUnsavedChanges(), n + ": the disk image was written");
}

}  // namespace

int main(int argc, char** argv)
{
    // --quick-code jvc|philips: the quick test typed as that model answers,
    // the code printed (tests/calibration_burst_decode.py decodes it).
    std::string quickModel;
    if (argc == 3 && std::string(argv[1]) == "--quick-code") quickModel = argv[2];
    if (!quickModel.empty() && quickModel != "jvc" && quickModel != "philips") {
        std::fprintf(stderr, "usage: %s [--quick-code jvc|philips]\n", argv[0]);
        return 2;
    }
    const std::string bin = findFile("tools/calibration/calib_payload.bin");
    if (bin.empty()) {
        std::fprintf(stderr, "missing tools/calibration/calib_payload.bin\n");
        return 1;
    }
    Payload pay;
    pay.bytes = readFile(bin);
    if (!decode(pay) || pay.patterns.empty()) {
        std::fprintf(stderr, "calib_payload.bin: not a calibration payload\n");
        return 1;
    }
    if (quickModel.empty()) spotChecks(pay);
    std::vector<uint8_t> sectors;
    std::string refusal;
    pom2::diskbuild::DirectBootSpec spec;
    spec.loadAddress = kLoad;
    spec.entryAddress = kEntry;
    if (!pom2::diskbuild::directBoot(pay.bytes, spec, sectors, refusal)) {
        std::fprintf(stderr, "directBoot: %s\n", refusal.c_str());
        return 1;
    }
    const fs::path dir = pom2test::tempDir() /
                         ("pom2_calibration_disk_test" + (quickModel.empty() ? std::string() : "_" + quickModel));
    fs::create_directories(dir);
    const std::string disk = (dir / "calib.dsk").string();
    std::ofstream(disk, std::ios::binary)
        .write(reinterpret_cast<const char*>(sectors.data()), static_cast<std::streamsize>(sectors.size()));

    const Config configs[] = {
        { "//e PAL 65C02", "roms/apple2e.rom", M6502::CpuMode::CMOS, VideoStandard::PAL },
        { "//e PAL NMOS", "roms/apple2e_unenh.rom", M6502::CpuMode::NMOS, VideoStandard::PAL },
        { "//e NTSC 65C02", "roms/apple2e.rom", M6502::CpuMode::CMOS, VideoStandard::NTSC },
    };
    if (!quickModel.empty()) {
        auto m = boot(configs[0], disk);
        const int g1 = indexOfId(pay, "G1");
        std::string code;
        if (m && g1 >= 0) {
            m->key(0x1B);
            m->runFrames(30);
            const bool jvc = quickModel == "jvc";
            code = driveQuick(*m, pay, g1,
                              modelAnswers(pay, g1, kQuickN,
                                           jvc ? pom2::calib::Model::Jvc : pom2::calib::Model::Philips,
                                           jvc ? 0 : 1),
                              "quick-code");
        }
        std::error_code ec2;
        fs::remove_all(dir, ec2);
        if (failures || code.size() != 35) {
            std::fprintf(stderr, "no code (%d failure(s))\n", failures);
            return 1;
        }
        std::printf("CODE %s\n", code.c_str());
        return 0;
    }
    for (const auto& c : configs) {
        runConfig(c, pay, disk);
        std::printf("%s: %s\n", c.name, failures ? "FAILED" : "ok");
        if (failures) break;
    }
    if (!failures)
        boot({ "//e PAL NMOS, 1K card", "roms/apple2e_unenh.rom", M6502::CpuMode::NMOS,
               VideoStandard::PAL, true }, disk);
    for (int mask : {1, 3, 5})
        if (!failures)
            boot({ "//e PAL NMOS, intermittent AUX", "roms/apple2e_unenh.rom",
                   M6502::CpuMode::NMOS, VideoStandard::PAL, false, mask }, disk);
    check(readFile(disk) == sectors, "the disk file changed");
    std::error_code ec;
    fs::remove_all(dir, ec);
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("calibration disk: %zu patterns, every access on its declared cycle\n", pay.patterns.size());
    return 0;
}
