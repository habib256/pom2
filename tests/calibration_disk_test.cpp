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
// On //e PAL with an NMOS 6502 (the unenhanced ROM) and a 65C02 (the
// enhanced one), and on //e NTSC with a 65C02. The payload is the committed
// build product tools/calibration/calib_payload.bin (tools/calibration/
// build.sh makes it from the sources; CI has no ca65).

#include "ColourBurst.h"
#include "DiskBuilder.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "M6502.h"
#include "Memory.h"

#include <algorithm>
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
constexpr uint16_t kLoad = 0x6000;
// status block (tools/calibration/engine.inc)
constexpr uint16_t ST_CUR = 0x10, ST_RUN = 0x11, ST_STD = 0x12, ST_O = 0x13, ST_AUX = 0x14,
                   ST_CPU = 0x15, ST_S1 = 0x17, ST_H1 = 0x18, ST_S2 = 0x19, ST_H2 = 0x1A,
                   ST_L = 0x1B, ST_N = 0x1C, ST_P = 0x1D, ST_FLD = 0x1E, ST_GEN = 0x1F,
                   INLIST = 0x37;

struct Access { int c; uint8_t sw; };
struct Kind { bool relative = false; std::vector<Access> acc; };
struct Pattern {
    std::string id;
    uint8_t flags = 0;
    int origin = 0, hook = 0, hookK = 0, hookOp = 0, vfirst = 0, vlast = -1;
    std::vector<Kind> kinds;
    std::vector<int> lineKind;   // 192, -1 = plain
};

struct Payload {
    std::vector<uint8_t> bytes;
    std::vector<Pattern> patterns;
    uint8_t at(uint16_t addr) const { return bytes.at(static_cast<size_t>(addr - kLoad)); }
    uint16_t word(uint16_t addr) const { return static_cast<uint16_t>(at(addr) | (at(addr + 1) << 8)); }
};

bool decode(Payload& p)
{
    if (p.bytes.size() < 32 || std::memcmp(&p.bytes[3], "POM2CAL", 7) != 0) return false;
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
};

struct Machine {
    Memory mem;
    std::unique_ptr<M6502> cpu;
    DiskIICard* card = nullptr;
    int lines = 312;
    uint64_t frameCycles = 20280;
    uint64_t lastSeen = 0;
    bool taken = false;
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
    check(pay.patterns.size() == 66, "66 patterns");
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

void runConfig(const Config& cfg, const Payload& pay, const std::string& disk)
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
    m->mem.setVideoStandard(cfg.std);
    m->lines = cfg.std == VideoStandard::PAL ? 312 : 262;
    m->frameCycles = static_cast<uint64_t>(m->lines) * 65;
    if (!m->mem.loadAppleIIRom(rom.c_str(), false)) {
        check(false, std::string(cfg.name) + ": cannot load " + rom);
        return;
    }
    m->cpu = std::make_unique<M6502>(&m->mem);
    m->mem.setCpu(m->cpu.get());
    auto d2 = std::make_unique<DiskIICard>();   // POM2's own boot PROM
    d2->setWriteBackEnabled(false);
    if (!d2->insertDisk(disk)) {
        check(false, std::string(cfg.name) + ": insertDisk");
        return;
    }
    m->card = d2.get();
    m->mem.slotBus().plug(6, std::move(d2));
    m->cpu->setCpuMode(cfg.cpu);
    m->cpu->hardReset();
    m->mem.slotBus().reset();

    // Boot to the contents page.
    for (int i = 0; i < 1500 && !(m->ram(INLIST) == 1 && m->cpu->getProgramCounter() >= kLoad); ++i)
        m->runFrames(1);
    const std::string n = cfg.name;
    check(m->ram(INLIST) == 1, n + ": the contents page never came");
    check(m->ram(ST_STD) == (cfg.std == VideoStandard::PAL ? 0 : 1), n + ": wrong standard found");
    check(m->ram(ST_CPU) == (cfg.cpu == M6502::CpuMode::CMOS ? 1 : 0), n + ": wrong CPU found");
    check(m->ram(ST_AUX) == 1, n + ": no aux memory found");
    if (failures) return;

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
        else checkFixed(*m, p, tag);
        if (failures > 20) return;
    }

    // The bench's keys: down = H1, '+' = 12; down = S2, '+' = $51 -> $52;
    // down = H2, '>' = 18 + 8 = 26; down = L, '<' = 56; then N, P.
    const Pattern& bench = pay.patterns.back();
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
        if (!waitKernel(*m, static_cast<int>(pay.patterns.size() - 1), gen, n + " bench key")) return;
        check(m->ram(s.addr) == s.want, n + ": bench key " + std::to_string(s.key) + " gives " +
                                            std::to_string(m->ram(s.addr)) + ", want " + std::to_string(s.want));
        checkBench(*m, bench, n + " F1 after key " + std::to_string(s.key));
    }

    // Navigation: "C" "1" "4" = C14; RETURN (help) keeps the timing; ESC lists.
    auto indexOf = [&](const std::string& id) {
        for (size_t i = 0; i < pay.patterns.size(); ++i)
            if (pay.patterns[i].id == id) return static_cast<int>(i);
        return -1;
    };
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
    m->key(0x1B);
    m->runFrames(30);
    check(m->ram(INLIST) == 1, n + ": ESC does not open the contents page");

    // Never a write: the image is not dirty and its file is unchanged.
    check(!m->card->driveImage(0).hasUnsavedChanges(), n + ": the disk image was written");
}

}  // namespace

int main()
{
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
    spotChecks(pay);
    std::vector<uint8_t> sectors;
    std::string refusal;
    pom2::diskbuild::DirectBootSpec spec;
    spec.loadAddress = kLoad;
    spec.entryAddress = kLoad;
    if (!pom2::diskbuild::directBoot(pay.bytes, spec, sectors, refusal)) {
        std::fprintf(stderr, "directBoot: %s\n", refusal.c_str());
        return 1;
    }
    const fs::path dir = fs::temp_directory_path() / "pom2_calibration_disk_test";
    fs::create_directories(dir);
    const std::string disk = (dir / "calib.dsk").string();
    std::ofstream(disk, std::ios::binary)
        .write(reinterpret_cast<const char*>(sectors.data()), static_cast<std::streamsize>(sectors.size()));

    const Config configs[] = {
        { "//e PAL 65C02", "roms/apple2e.rom", M6502::CpuMode::CMOS, VideoStandard::PAL },
        { "//e PAL NMOS", "roms/apple2e_unenh.rom", M6502::CpuMode::NMOS, VideoStandard::PAL },
        { "//e NTSC 65C02", "roms/apple2e.rom", M6502::CpuMode::CMOS, VideoStandard::NTSC },
    };
    for (const auto& c : configs) {
        runConfig(c, pay, disk);
        std::printf("%s: %s\n", c.name, failures ? "FAILED" : "ok");
        if (failures) break;
    }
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
