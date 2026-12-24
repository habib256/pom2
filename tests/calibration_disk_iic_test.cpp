// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The //c calibration disk (docs/calibration_disk_iic.md, tools/calibration/),
// BOOTED in POM2 through the SDK facade and walked screen by screen. What is
// pinned is that the disk measures what it says and harms nothing:
//
//   * it boots on a //c, shows M1 FIRST, before any access to AN3 ($C05E /
//     $C05F) or 80COL ($C00C / $C00D), and the Chat Mauve adapter is still
//     in its power-on latch there;
//   * every soft-switch access of every screen lands on the line and hpos
//     its descriptor declares, in every collected frame, with nothing else;
//   * the adapter's latch is the one each M screen declares; the reel's 24
//     one-shot cases land on their declared lines and hpos and end in the
//     latch POM2's rule gives (COL140 up, BW560 down); TAB runs it alone;
//   * the results page: every line's check digit, the lock calibration
//     (floating bus +0 at six spots, the VBLINT reads), the identity and the
//     CRC-32 of both ROM banks against the ROM file, the power-on RAM;
//   * hazards: no access to $C0C0-$C0CF, exactly two to $C020-$C02F on a
//     32 KB ROM (none on ROM 255), no write to $C100-$CFFF, no IWM mode or
//     drive write switch, no serial write or data read (the opt-in test aside,
//     which restores the registers), only the I/O addresses the disk names;
//     the VBL interrupt disarmed out of the kernel; the adapter left in
//     COL140; a //c Plus slowed, then put back by Q; Ctrl-Reset back to the
//     contents page (a //c Plus slowed again); the disk never written.
//
// Machines: //c PAL with the adapter, //c PAL without, //c NTSC on ROM 255
// (16 KB), //c Plus (its CGGA seated). The payload is the committed build
// product tools/calibration/calib_iic_payload.bin (CI has no ca65).
//
// `test_calibration_disk_iic --shots DIR` also writes every screen as a PPM
// (RGB monitor, //c PAL composite, //c NTSC composite) for contact sheets.

#include "TestTempPath.h"
#include "DiskBuilder.h"
#include "pom2/core.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace fs = std::filesystem;
using pom2::Core;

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

// ── the payload's description of itself (calib_iic.s header) ─────────────
constexpr uint16_t kLoad = 0x0C00, kEntry = 0x6000;
constexpr uint16_t ST_CUR = 0x10, ST_RUN = 0x11, ST_STD = 0x12, ST_GEN = 0x1F, INLIST = 0x37;

struct Access { int c; uint8_t sw; };
struct Kind { bool relative = false; std::vector<Access> acc; };
struct Pattern {
    std::string id;
    uint8_t flags = 0, xflags = 0, special = 0, latch = 0xFF;
    int origin = 0, hook = 0, vfirst = 0, vlast = -1;
    std::vector<Kind> kinds;
    std::vector<int> lineKind;
};
struct ReelEntry { int f, line, h; uint8_t sw; };
struct ReelCase { uint8_t page2 = 0, latch = 0; std::vector<ReelEntry> e; };

struct Payload {
    std::vector<uint8_t> bytes;
    uint16_t lcLoad = 0, lcRun = 0, lcSize = 0;
    std::vector<Pattern> patterns;
    std::vector<ReelCase> reel;
    std::map<std::string, uint16_t> addr;   // BSS addresses the header names
    std::vector<uint8_t> probeExp, verifyExp;
    uint8_t zXfl = 0, zReelCase = 0, zReelRun = 0, zAuto = 0;

    uint8_t at(uint16_t a) const
    {
        if (lcSize && a >= lcRun && a < lcRun + lcSize) return bytes.at(size_t(a - lcRun + lcLoad - kLoad));
        return bytes.at(size_t(a - kLoad));
    }
    uint16_t word(uint16_t a) const { return uint16_t(at(a) | (at(uint16_t(a + 1)) << 8)); }
};

bool decode(Payload& p)
{
    if (p.bytes.size() < 0x5500 || std::memcmp(&p.bytes[kEntry - kLoad + 3], "POM2CAL", 7) != 0) return false;
    if (p.at(0x600A) != 2) return false;
    p.lcLoad = p.word(0x6011), p.lcRun = p.word(0x6013), p.lcSize = p.word(0x6015);
    const int count = p.at(0x600B);
    const uint16_t lo = p.word(0x600C), hi = p.word(0x600E);
    for (int i = 0; i < count; ++i) {
        const uint16_t d = uint16_t(p.at(uint16_t(lo + i)) | (p.at(uint16_t(hi + i)) << 8));
        Pattern pat;
        pat.id = std::string(1, char(p.at(d))) + std::to_string(p.at(uint16_t(d + 1)));
        pat.flags = p.at(uint16_t(d + 2));
        pat.origin = int8_t(p.at(uint16_t(d + 3)));
        pat.hook = p.at(uint16_t(d + 4));
        pat.vfirst = p.at(uint16_t(d + 7));
        pat.vlast = p.at(uint16_t(d + 8)) == 0xFF ? -1 : p.at(uint16_t(d + 8));
        const int nk = p.at(uint16_t(d + 9));
        uint16_t k = p.word(uint16_t(d + 14));
        for (int j = 0; j < nk; ++j) {
            Kind kind;
            const uint8_t n = p.at(k);
            kind.relative = (n & 0x80) != 0;
            for (int a = 0; a < (n & 0x7F); ++a)
                kind.acc.push_back({ p.at(uint16_t(k + 1 + 2 * a)), p.at(uint16_t(k + 2 + 2 * a)) });
            k = uint16_t(k + 1 + 2 * (n & 0x7F));
            pat.kinds.push_back(kind);
        }
        uint16_t r = p.word(uint16_t(d + 16));
        while (pat.lineKind.size() < 192) {
            const int cnt = p.at(r), kk = p.at(uint16_t(r + 1));
            for (int j = 0; j < cnt; ++j) pat.lineKind.push_back(kk == 0xFF ? -1 : kk);
            r = uint16_t(r + 2);
        }
        pat.xflags = p.at(uint16_t(d + 18));
        pat.special = p.at(uint16_t(d + 19));
        pat.latch = p.at(uint16_t(d + 20));
        p.patterns.push_back(pat);
    }
    const uint16_t rlo = p.word(0x6017), rhi = p.word(0x6019);
    for (int i = 0; i < p.at(0x601B); ++i) {
        const uint16_t c = uint16_t(p.at(uint16_t(rlo + i)) | (p.at(uint16_t(rhi + i)) << 8));
        ReelCase rc;
        rc.page2 = p.at(c);
        rc.latch = p.at(uint16_t(c + 1));
        const int n = p.at(uint16_t(c + 6));
        for (int j = 0; j < n; ++j) {
            const uint16_t e = uint16_t(c + 7 + 4 * j);
            rc.e.push_back({ p.at(e) & 1, p.at(uint16_t(e + 1)) | ((p.at(e) >> 1) & 1) << 8, p.at(uint16_t(e + 2)),
                             p.at(uint16_t(e + 3)) });
        }
        p.reel.push_back(rc);
    }
    const char* names[] = { "resbuf", "vr", "crc0", "crc1", "s0m", "boot_warm", "m1_valid" };
    for (int i = 0; i < 7; ++i) p.addr[names[i]] = p.word(uint16_t(0x601C + 2 * i));
    const int probeN = p.at(0x602E);
    for (int i = 0; i < probeN; ++i) p.probeExp.push_back(p.at(uint16_t(p.word(0x602A) + i)));
    for (int i = 0; i < 6; ++i) p.verifyExp.push_back(p.at(uint16_t(p.word(0x602C) + i)));
    p.zXfl = p.at(0x602F), p.zReelCase = p.at(0x6030), p.zReelRun = p.at(0x6031), p.zAuto = p.at(0x6032);
    const char* more[] = { "crc1_ok", "cnt_bcd", "ser_done", "ser_save", "s0_lc", "ser_fr", "ser_res", "s0a",
                           "isplus", "plus_spd" };
    for (int i = 0; i < 10; ++i) p.addr[more[i]] = p.word(uint16_t(0x6033 + 2 * i));
    p.addr["wait_key"] = p.word(0x604D);
    return !p.patterns.empty();
}

// ── the I/O addresses the disk may touch (docs/calibration_disk_iic.md § Hazards)
bool allowedIo(uint16_t a, bool write, bool serialOptIn)
{
    if (a >= 0xC0C0 && a <= 0xC0CF) return false;
    if (a <= 0xC00F) return true;                          // keyboard reads, MMU/80COL writes
    if (a == 0xC010) return true;                         // the strobe, cleared by a store (on_key)
    if (!write && (a == 0xC011 || a == 0xC012 || a == 0xC019 || a == 0xC01A || a == 0xC028 || a == 0xC041))
        return true;
    if (a >= 0xC050 && a <= 0xC05F) return true;          // display, DHIRES; $C05A/B the VBL mask, the CGGA
    if (!write && a >= 0xC060 && a <= 0xC067) return true;
    if (a == 0xC070 || (!write && a == 0xC07E)) return true;
    if (write && (a == 0xC078 || a == 0xC079)) return true;
    if (!write && (a == 0xC080 || a == 0xC082 || a == 0xC083)) return true;   // LC: stage 0, data
    if (!write && a == 0xC0E8) return true;                // drive motor off
    if (!write && (a == 0xC090 || a == 0xC097 || a == 0xC0A0 || a == 0xC0A7)) return true;
    const int low = a & 0xFF;
    if (!write && ((low >= 0x99 && low <= 0x9B) || (low >= 0x9D && low <= 0x9F) || (low >= 0xA9 && low <= 0xAB) ||
                   (low >= 0xAD && low <= 0xAF)) && a < 0xC0B0)
        return true;
    if (serialOptIn && write && (a == 0xC0A8 || a == 0xC0AA || a == 0xC0AB)) return true;
    return false;
}

struct Ev { uint64_t cycle; uint16_t a; bool w; };

struct Config {
    const char* name;
    pom2::Machine machine;
    pom2::VideoTiming timing;
    const char* rom;
    bool adapter;
};

struct Rig {
    const Payload& pay;
    std::unique_ptr<Core> core;
    Config cfg;
    int lines = 312;
    uint64_t frame = 20280;
    int64_t beamOffset = 0;            // //c Plus: CPU cycles run ahead while fast
    bool started = false, serialOptIn = false, logAll = true;
    std::vector<Ev> log;
    std::vector<std::string> ioErrors;
    int c02x = 0;
    std::vector<uint8_t> rom;
    std::vector<uint8_t> lcAtStart, auxAtStart;   // the RAM stage 0 reads, as POM2 held it

    explicit Rig(const Payload& p) : pay(p) {}

    uint8_t ram(uint16_t a)
    {
        uint8_t v = 0;
        core->readRam(pom2::RamBank::Main, a, &v, 1);
        return v;
    }
    void runFrames(int n)
    {
        for (int i = 0; i < n; ++i) {
            if (cfg.machine == pom2::Machine::AppleIIcPlus) core->runVideo(int(frame));
            else core->run(int(frame));
        }
    }
    void key(uint8_t k) { core->queueKey(k); }
    std::string textRow(int r)
    {
        std::string s;
        const uint16_t base = uint16_t(0x400 + 0x80 * (r % 8) + 0x28 * (r / 8));
        for (int c = 0; c < 40; ++c) {
            const char ch = char(ram(uint16_t(base + c)) & 0x7F);
            s.push_back(ch >= 0x20 && ch < 0x60 ? ch : (ch < 0x20 ? char(ch + 0x40) : ch));
        }
        return s;
    }
    std::pair<int, int> pos(uint64_t cycle) const
    {
        const uint64_t c = uint64_t(int64_t(cycle) - beamOffset) % frame;
        return { int(c / 65), int(c % 65) };
    }
};

std::string gShots;   // --shots DIR

// The frame on screen as a PPM: DIR/<tag>/<name>.ppm (RGB monitor with the
// adapter, else the composite picture).
void shot(Rig& r, const std::string& tag, const std::string& name)
{
    if (gShots.empty()) return;
    r.runFrames(3);   // a whole frame drawn after the last change
    Core& c = *r.core;
    if (r.cfg.adapter) {
        c.setRgbMonitor(true);
        c.setDisplayMode(pom2::DisplayMode::Rgb);
    } else {
        c.setDisplayMode(pom2::DisplayMode::CompositeOpenEmulator);   // the application's default
    }
    const auto fb = c.renderFrame();
    if (!fb.pixels || fb.width <= 0) return;
    const fs::path dir = fs::path(gShots) / tag;
    fs::create_directories(dir);
    std::ofstream f(dir / (name + ".ppm"), std::ios::binary);
    f << "P6\n" << fb.width << " " << fb.height << "\n255\n";
    for (int i = 0; i < fb.width * fb.height; ++i) {
        const uint32_t p = fb.pixels[i];
        const char px[3] = { char(p & 0xFF), char((p >> 8) & 0xFF), char((p >> 16) & 0xFF) };
        f.write(px, 3);
    }
}
std::string shotTag(const Config& c)
{
    if (c.adapter) return "rgb";
    if (c.machine == pom2::Machine::AppleIIcPlus) return "plus";
    return c.timing == pom2::VideoTiming::PAL ? "pal" : "ntsc";
}

bool boot(Rig& r, const std::string& disk)
{
    pom2::CoreConfig cc;
    cc.machine = r.cfg.machine;
    cc.timing = r.cfg.timing;
    r.core = std::make_unique<Core>(cc);
    Core& c = *r.core;
    const std::string rom = findFile(r.cfg.rom);
    r.rom = readFile(rom);
    if (!c.loadRom(rom, r.rom.size() > 0x4000)) return false;
    const std::string chr = findFile("roms/apple2e_char.rom");
    if (!chr.empty()) c.loadCharacterRom(chr);
    if (r.cfg.machine == pom2::Machine::AppleIIcPlus) {
        if (!c.setAccelerator(pom2::Accelerator::ZipChip)) return false;   // its CGGA; the Disk II is built in
    } else if (!c.attachDiskII("", "", 6)) return false;
    if (r.cfg.adapter && !c.attachRgbCard(7, pom2::RgbCardModel::LeChatMauveIIcAdapter)) return false;
    if (!c.insertDisk(0, disk)) return false;
    r.lines = r.cfg.timing == pom2::VideoTiming::PAL ? 312 : 262;
    r.frame = uint64_t(r.lines) * 65;
    c.setBusWatch([&r](uint16_t a, uint8_t, bool w, uint64_t cyc) {
        if (!r.started) {
            // the JMP at the entry: an opcode fetch with the PC there (the
            // loader's indexed stores also read the address, from the ROM)
            if (!w && a == kEntry && (r.core->cpuState().programCounter & 0xFF00) == (kEntry & 0xFF00)) {
                r.started = true;
                r.lcAtStart.assign(0x3000, 0);
                r.core->readRam(pom2::RamBank::LanguageCard2, 0xD000, r.lcAtStart.data(), 0x1000);
                r.core->readRam(pom2::RamBank::LanguageCardHigh, 0xE000, r.lcAtStart.data() + 0x1000, 0x2000);
                r.auxAtStart.assign(0xB400, 0);
                r.core->readRam(pom2::RamBank::Aux, 0x0C00, r.auxAtStart.data(), 0xB400);
            }
            return;
        }
        if (a < 0xC000) return;                  // the payload's entry, watched to start the log
        if (r.core->cpuState().programCounter >= 0xC100) return;   // the firmware (a Ctrl-Reset), not the disk
        if (a >= 0xC100) {
            if (w) r.ioErrors.push_back("write to $" + std::to_string(a));
            return;
        }
        if (a >= 0xC020 && a <= 0xC02F) ++r.c02x;
        if (!allowedIo(a, w, r.serialOptIn)) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%s $%04X (PC $%04X)", w ? "write" : "read", a,
                          r.core->cpuState().programCounter);
            if (r.ioErrors.size() < 20) r.ioErrors.push_back(buf);
        }
        if (r.logAll) r.log.push_back({ cyc, a, w });
    });
    c.watchAddresses(kEntry, kEntry, true, false);
    c.watchAddresses(0xC000, 0xC0FF, true, true);
    c.watchAddresses(0xC100, 0xCFFF, false, true);
    // A //c Plus's cold start boots its internal 3.5" drive first: the 5.25"
    // disk is booted as the GUI's Boot does (its $C600, after a cold boot).
    if (r.cfg.machine == pom2::Machine::AppleIIcPlus) return c.bootDisk();
    c.coldBoot();
    return true;
}

// Expected accesses of one frame of pattern p: (cycle in frame, address, write).
using Acc = std::tuple<int, uint16_t, bool>;
void add(std::vector<Acc>& out, int cyc, uint8_t sw, int frame)
{
    out.emplace_back(((cyc % frame) + frame) % frame, uint16_t(0xC000 | sw), sw < 0x50);
}
std::vector<Acc> expected(const Pattern& p, int lines, int origin)
{
    std::vector<Acc> out;
    const int frame = lines * 65;
    for (int y = 0; y < 192; ++y) {
        const int k = p.lineKind[size_t(y)];
        if (k < 0) continue;
        for (const auto& a : p.kinds[size_t(k)].acc) add(out, y * 65 + a.c, a.sw, frame);
    }
    for (const auto& a : p.kinds[size_t(p.vfirst)].acc)
        add(out, 192 * 65 + (p.kinds[size_t(p.vfirst)].relative ? origin + 6 + a.c : a.c), a.sw, frame);
    if (p.vlast >= 0)
        for (const auto& a : p.kinds[size_t(p.vlast)].acc) add(out, (lines - 1) * 65 + a.c, a.sw, frame);
    // the key poll at line 200, every frame: JSR at hpos o, LDA $C000 3 cycles in
    out.emplace_back(200 * 65 + origin + 9, uint16_t(0xC000), false);
    std::sort(out.begin(), out.end());
    return out;
}

// The accesses the CPU made in frames [f0, f1) of the log, video switches only.
std::map<uint64_t, std::vector<Acc>> framesOf(Rig& r)
{
    std::map<uint64_t, std::vector<Acc>> out;
    for (const auto& e : r.log) {
        const bool video = (e.a >= 0xC050 && e.a <= 0xC05F) || (e.a <= 0xC00F && (e.w || e.a == 0xC000));
        if (!video) continue;
        const uint64_t c = uint64_t(int64_t(e.cycle) - r.beamOffset);
        out[c / r.frame].emplace_back(int(c % r.frame), e.a, e.w);
    }
    return out;
}

Rig* gDbg = nullptr;

std::string accText(const Acc& a)
{
    char buf[64];
    std::snprintf(buf, sizeof buf, "line %d hpos %d %s $%04X", std::get<0>(a) / 65, std::get<0>(a) % 65,
                  std::get<2>(a) ? "W" : "R", std::get<1>(a));
    return buf;
}

bool sameFrame(const std::vector<Acc>& want, std::vector<Acc> got, const std::string& what)
{
    std::sort(got.begin(), got.end());
    // a STA abs,X on $C00x may add the 65C02's dummy read; ignore keyboard reads but the poll's
    got.erase(std::remove_if(got.begin(), got.end(), [&](const Acc& a) {
                  return !std::get<2>(a) && std::get<1>(a) >= 0xC001 && std::get<1>(a) <= 0xC00F;
              }), got.end());
    if (got == want) return true;
    std::fprintf(stderr, "FAIL: %s: %zu accesses, %zu expected\n", what.c_str(), got.size(), want.size());
    if (gDbg) std::fprintf(stderr, "    (PC $%04X)\n", gDbg->core->cpuState().programCounter);
    size_t shown = 0;
    for (const auto& e : want)
        if (!std::binary_search(got.begin(), got.end(), e) && shown++ < 6)
            std::fprintf(stderr, "    missing  %s\n", accText(e).c_str());
    for (const auto& e : got)
        if (!std::binary_search(want.begin(), want.end(), e) && shown++ < 12)
            std::fprintf(stderr, "    extra    %s\n", accText(e).c_str());
    ++failures;
    return false;
}

bool waitKernel(Rig& r, int index, uint8_t gen, const std::string& what)
{
    for (int i = 0; i < 600; ++i) {
        r.runFrames(1);
        if (r.ram(ST_RUN) == 1 && r.ram(ST_GEN) != gen && (index < 0 || r.ram(ST_CUR) == index)) {
            r.runFrames(14);
            return true;
        }
    }
    check(false, what + ": the kernel never started");
    return false;
}

// A text page is up when the CPU sits in wait_key (LDA $C000 / BPL).
bool idleOnText(Rig& r)
{
    const uint16_t pc = r.core->cpuState().programCounter, wk = r.pay.addr.at("wait_key");
    return r.ram(ST_RUN) == 0 && pc >= wk && pc < wk + 5;
}

// A key that restarts the kernel (the reel's keys): wait for the new kernel.
bool pressKernel(Rig& r, uint8_t key)
{
    const uint8_t gen = r.ram(ST_GEN);
    r.key(key);
    for (int i = 0; i < 600; ++i) {
        r.runFrames(1);
        if (r.ram(ST_RUN) == 1 && r.ram(ST_GEN) != gen) {
            r.runFrames(10);
            return true;
        }
    }
    return false;
}

void pressIdle(Rig& r, uint8_t key)
{
    r.key(key);
    r.runFrames(2);
    for (int i = 0; i < 600 && !idleOnText(r); ++i) r.runFrames(1);
}

bool waitText(Rig& r, const std::string& text, int row)
{
    for (int i = 0; i < 600; ++i) {
        r.runFrames(1);
        if (idleOnText(r) && r.textRow(row).find(text) != std::string::npos) return true;
    }
    return false;
}

void checkFrames(Rig& r, const Pattern& p, const std::string& tag, int n = 5)
{
    const auto want = expected(p, r.lines, p.origin);
    r.log.clear();
    const uint64_t now = uint64_t(int64_t(r.core->cpuState().cycles) - r.beamOffset) / r.frame;
    r.runFrames(n + 2);
    auto frames = framesOf(r);
    int i = 0;
    for (uint64_t f = now + 1; f < now + 1 + uint64_t(n); ++f)
        if (!sameFrame(want, frames[f], tag + " frame " + std::to_string(i++))) break;
}

// F1: kind 0 is rebuilt by the disk from the live values in the status block.
void checkBench(Rig& r, const Pattern& p, const std::string& tag)
{

    const int h1 = r.ram(0x18), h2 = r.ram(0x1A);
    int span = h2 - h1;
    if (span <= 0) span += 65;
    Pattern q = p;
    q.origin = h1 - 9 - (span == 48 ? 1 : 0);
    check(r.ram(0x13) == uint8_t(q.origin), tag + ": origin");
    q.kinds[0].acc = { { h1, r.ram(0x17) }, { h1 + span, r.ram(0x19) } };
    q.lineKind.assign(192, -1);
    const int L = r.ram(0x1B), N = r.ram(0x1C), P = r.ram(0x1D);
    for (int y = L; y < L + N && y < 192; y += P) q.lineKind[size_t(y)] = 0;
    checkFrames(r, q, tag);
}

pom2::RgbDhgrMode latchMode(uint8_t latch)
{
    switch (latch) {
        case 0: return pom2::RgbDhgrMode::Mono560;
        case 1: return pom2::RgbDhgrMode::Mixed;
        default: return pom2::RgbDhgrMode::Color140;   // 10 folds to COL140 on the adapter
    }
}

uint32_t crc32(const std::vector<uint8_t>& rom, size_t base, bool plus)
{
    uint32_t c = 0xFFFFFFFFu;
    for (uint32_t a = 0xC100; a <= 0xFFFF; ++a) {
        if (plus && a >= 0xCC00 && a < 0xD000) continue;
        c ^= rom[base + (a - 0xC000)];
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

// What stage 0 must report for a range of pages (machine_iic.s cls_range):
// the first page's class (its first 4 bytes, when the page repeats them),
// pages of that class / pages, MIX pages.
std::string ramLine(const char* name, const std::vector<uint8_t>& mem)
{
    const size_t pages = mem.size() / 256;
    auto cls = [&](size_t pg, uint8_t sig[4]) {
        for (int i = 0; i < 4; ++i) sig[i] = mem[pg * 256 + size_t(i)];
        for (int i = 0; i < 256; ++i)
            if (mem[pg * 256 + size_t(i)] != sig[i & 3]) return false;
        return true;
    };
    uint8_t ref[4], sig[4];
    cls(0, ref);
    int same = 0, mix = 0;
    for (size_t pg = 0; pg < pages; ++pg) {
        if (!cls(pg, sig)) ++mix;   // the //c ROM's IRQ vector at LC $FFFE, for one
        else if (std::memcmp(sig, ref, 4) == 0) ++same;
    }
    char buf[80];
    std::snprintf(buf, sizeof buf, "RAM %s %02X%02X%02X%02X %d/%zu MIX %d", name, ref[0], ref[1], ref[2], ref[3],
                  same, pages, mix);
    return buf;
}

char checkDigit(const std::string& line)
{
    int sum = 0, w = 1;
    for (char ch : line) {
        sum = (sum + w * int(uint8_t(ch))) % 11;
        w = w == 10 ? 1 : w + 1;
    }
    return sum == 10 ? 'X' : char('0' + sum);
}

void checkResults(Rig& r, const std::string& n)
{
    const bool plus = r.cfg.machine == pom2::Machine::AppleIIcPlus;
    std::map<std::string, std::string> lines;
    for (int row = 2; row < 17; ++row) {
        std::string s = r.textRow(row);
        const char digit = s[39];
        std::string body = s.substr(0, 38);
        while (!body.empty() && body.back() == ' ') body.pop_back();
        check(checkDigit(body) == digit, n + ": check digit of \"" + body + "\"");
        lines[body.substr(0, body.find(' '))] += body + "\n";
        std::printf("  %s R1 | %s %c\n", n.c_str(), body.c_str(), digit);
    }
    auto has = [&](const std::string& key, const std::string& text) {
        check(lines[key].find(text) != std::string::npos,
              n + ": results " + key + " lacks \"" + text + "\": " + lines[key]);
    };
    const size_t b0 = r.rom.size() > 0x4000 ? 0 : 0;
    char buf[64];
    std::snprintf(buf, sizeof buf, "ID %02X %02X %02X", r.rom[b0 + 0x3BB3], r.rom[b0 + 0x3BC0], r.rom[b0 + 0x3BBF]);
    has("ID", buf);
    has("ID", r.cfg.timing == pom2::VideoTiming::PAL ? "PAL 20280 COLD" : "NTSC 17030 COLD");
    has("VBLINT", "0 1 1 0 1 0 OK");
    // Check where the sweep landed independently of its displayed bits.
    int trials = 0;
    for (size_t i = 1; i < r.log.size(); ++i) {
        const auto& sw = r.log[i-1];
        const auto& rd = r.log[i];
        if (!sw.w || (sw.a != 0xC070 && sw.a != 0xC05B) || rd.a != 0xC019) continue;
        const int edge = 192 * 65 - 1; // first bus cycle seeing VBLINT
        const int t = edge + trials % 7 - 3;
        check(sw.a == (trials < 7 ? 0xC070 : 0xC05B) &&
              r.pos(sw.cycle) == std::make_pair(t / 65, t % 65) &&
              rd.cycle - sw.cycle == uint64_t(edge + 6500 - t),
              n + ": wrong VBL sweep timing at trial " + std::to_string(trials));
        ++trials;
    }
    check(trials == 14, n + ": missing VBL sweep trials");
    has("EDGE", "1110000 1110000 DC00 FC00 5C01");
    has("FBUS", "+0 +0 +0 +0 +0 +0 OK");
    std::snprintf(buf, sizeof buf, "CRC0 %08X", crc32(r.rom, 0, plus));
    has("LC", buf);
    if (r.rom.size() > 0x4000) std::snprintf(buf, sizeof buf, "CRC1 %08X", crc32(r.rom, 0x4000, plus));
    else std::snprintf(buf, sizeof buf, "CRC1 NONE");
    has("LC", buf);
    has("RAM", ramLine("MAIN LC", r.lcAtStart));
    has("RAM", ramLine("AUX", r.auxAtStart));
    has("CPU", "CPU 65C02 DECIMAL-Z 1");
    has("PLUS", plus ? "PLUS " : "PLUS NONE");
}

void runConfig(const Config& cfg, const Payload& pay, const std::string& disk, const std::string& shots)
{
    if (findFile(cfg.rom).empty()) {
        std::printf("SKIP: %s (no %s)\n", cfg.name, cfg.rom);
        return;
    }
    Rig r(pay);
    gDbg = &r;
    r.cfg = cfg;
    const std::string n = cfg.name;
    if (!boot(r, disk)) {
        check(false, n + ": boot setup: " + (r.core ? r.core->lastError() : std::string()));
        return;
    }
    const bool plus = cfg.machine == pom2::Machine::AppleIIcPlus;
    const bool rom255 = r.rom.size() <= 0x4000;

    // Boot: M1 must come first, with nothing touching AN3 or 80COL before it.
    for (int i = 0; i < 1500 && !(r.ram(ST_RUN) == 1 && r.ram(ST_GEN) == 1); ++i) r.runFrames(1);
    check(r.started, n + ": the payload never started");
    check(r.ram(ST_RUN) == 1 && r.ram(ST_CUR) == 0, n + ": M1 is not the first screen");
    check(r.ram(ST_STD) == (cfg.timing == pom2::VideoTiming::PAL ? 0 : 1), n + ": wrong standard found");
    for (const auto& e : r.log) {
        const bool an3 = e.a == 0xC05F, col = e.w && (e.a == 0xC00C || e.a == 0xC00D);
        if (an3 || col) {
            check(false, n + ": AN3 / 80COL touched before M1 (" + std::to_string(e.a) + ")");
            break;
        }
    }
    if (failures) return;
    if (plus) {   // the CPU's cycles ran ahead while the CGGA was fast: find the beam's
        r.runFrames(14);
        const Pattern& m1 = pay.patterns[0];
        const int want = 192 * 65 + m1.kinds[size_t(m1.vfirst)].acc[0].c;
        r.log.clear();
        r.runFrames(2);
        for (const auto& e : r.log)
            if (e.a == 0xC05E) { r.beamOffset = int64_t(e.cycle % r.frame) - want; break; }
        check(r.core->cpuSpeedMultiplier() < 1.01, n + ": the //c Plus was not slowed down");
    } else {
        r.runFrames(14);
    }
    if (cfg.adapter)
        check(r.core->rgbDhgrMode() == pom2::RgbDhgrMode::Color140,
              n + ": the adapter is not in its power-on COL140 at M1");
    check(r.ram(pay.addr.at("m1_valid")) == 1 && r.ram(pay.addr.at("boot_warm")) == 0, n + ": M1 not a cold boot");
    checkFrames(r, pay.patterns[0], n + " M1");
    shot(r, shotTag(cfg), "M01");

    // Every screen with SPACE (the reel: SPACE steps its 24 cases first).
    const bool full = cfg.adapter || !shots.empty();
    for (size_t i = 1; i < pay.patterns.size(); ++i) {
        const Pattern& p = pay.patterns[i];
        const std::string tag = n + " " + p.id;
        if (!full && !(p.id == "M2" || p.id == "M13" || p.id == "R1" || p.id == "P1" || p.id == "P9" ||
                       p.id == "G1" || p.id == "G13" || p.id == "G14" || p.id == "G16" || p.id == "F1" ||
                       p.id == "G18"))
            continue;                            // the others: on the adapter machine
        uint8_t gen = r.ram(ST_GEN);
        if (full) r.key(' ');
        else {
            for (size_t k = 0; k + 1 < p.id.size(); ++k) {
                // a letter or a first digit shows a screen: a kernel, or a text page
                const uint8_t g = r.ram(ST_GEN);
                r.key(uint8_t(p.id[k]));
                for (int f = 0; f < 600; ++f) {
                    r.runFrames(1);
                    if ((r.ram(ST_RUN) == 1 && r.ram(ST_GEN) != g) || idleOnText(r)) break;
                }
            }
            gen = r.ram(ST_GEN);
            // R alone can already have opened R1. Measure the final visit.
            if (p.id == "R1") r.log.clear();
            r.key(uint8_t(p.id.back()));
        }
        if (p.xflags & 1) {   // a text screen
            const std::string title = p.id + " ";
            check(waitText(r, title, 0), tag + ": the text screen never came");
            if (p.id == "R1") {
                check(waitText(r, "SPACE: NEXT", 20), tag + ": the results page never finished");
                checkResults(r, n);
            }
            shot(r, shotTag(cfg), std::string(1, p.id[0]) + (p.id.size() < 3 ? "0" : "") + p.id.substr(1));
            if (cfg.adapter)
                check(r.core->rgbDhgrMode() == pom2::RgbDhgrMode::Color140, tag + ": adapter not in COL140");
            continue;
        }
        if (!waitKernel(r, int(i), gen, tag)) return;
        check(r.ram(ST_CUR) == i, tag + ": wrong screen");
        if (p.flags & 8) {   // the bench: its default, then two keys (S1 -> $C000 80STORE OFF... and back)
            checkBench(r, p, tag);
            pressKernel(r, 0x0A);                  // field H1
            pressKernel(r, '+');                   // 12
            check(r.ram(0x18) == 12, tag + ": '+' on H1");
            checkBench(r, p, tag + " H1+1");
            pressKernel(r, 0x0B);                  // field S1
            for (int k = 0; k < 6; ++k) pressKernel(r, '>');   // 48 steps of 16 switches: S1 back to $51
            check(r.ram(0x17) == 0x51, tag + ": the //c switch list has 16 entries");
            pressKernel(r, '-');                   // $50
            pressKernel(r, '-');                   // $01: 80STORE ON
            check(r.ram(0x17) == 0x01, tag + ": 80STORE is on the bench");
            checkBench(r, p, tag + " 80STORE");
        } else {
            checkFrames(r, p, tag);
        }
        shot(r, shotTag(cfg), std::string(1, p.id[0]) + (p.id.size() < 3 ? "0" : "") + p.id.substr(1));
        if (cfg.adapter && p.latch != 0xFF && p.id != "M17")
            check(r.core->rgbDhgrMode() == latchMode(p.latch), tag + ": adapter latch");
        if (p.xflags & 2) {   // the reel
            for (size_t c = 0; c < pay.reel.size(); ++c) {
                const ReelCase& rc = pay.reel[c];
                const std::string ct = tag + " case " + std::to_string(c + 1);
                if (c > 0) {
                    const uint8_t g = r.ram(ST_GEN);
                    r.log.clear();
                    r.key(' ');
                    if (!waitKernel(r, int(i), g, ct)) return;
                    check(r.ram(pay.zReelCase) == c, ct + ": reel_case");
                    // the one-shot: each entry once, at its line and hpos, in order
                    std::vector<std::pair<int, int>> seen;
                    std::vector<std::tuple<int, int, uint16_t>> got;
                    for (const auto& e : r.log) {
                        const bool video = (e.a >= 0xC050 && e.a <= 0xC05F) || (e.w && e.a <= 0xC00F);
                        if (!video) continue;
                        const auto pp = r.pos(e.cycle);
                        got.emplace_back(pp.first, pp.second, e.a);
                    }
                    size_t from = 0;
                    for (const auto& en : rc.e) {
                        bool found = false;
                        for (size_t g2 = from; g2 < got.size(); ++g2)
                            if (std::get<0>(got[g2]) == en.line && std::get<1>(got[g2]) == en.h &&
                                std::get<2>(got[g2]) == (0xC000 | en.sw)) {
                                found = true;
                                from = g2 + 1;
                                break;
                            }
                        if (!found) {
                            check(false, ct + ": one-shot access line " + std::to_string(en.line) + " hpos " +
                                             std::to_string(en.h) + " $C0" + std::to_string(en.sw));
                            break;
                        }
                    }
                }
                checkFrames(r, p, ct, 3);
                {
                    // 32: GCC 15 sizes %zu at 20 digits (-Wformat-truncation, Linux CI).
                    char nm[32];
                    std::snprintf(nm, sizeof nm, "M19_case%02zu", c + 1);
                    shot(r, shotTag(cfg), nm);
                }
                if (cfg.adapter)
                    check(r.core->rgbDhgrMode() == latchMode(rc.latch), ct + ": the case's latch");
                if (failures > 20) return;
            }
            // TAB: automatic. Back to case 1 first (LEFT x 23), then TAB and wait.
            for (int k = 0; k < 23; ++k) pressKernel(r, 0x08);
            check(r.ram(pay.zReelCase) == 0, tag + ": LEFT does not walk the reel back");
            pressKernel(r, 0x09);
            check(r.ram(pay.zAuto) == 1, tag + ": TAB does not start the automatic reel");
            const int perRun = cfg.timing == pom2::VideoTiming::PAL ? 100 : 120;
            r.runFrames(3 * (perRun + 60) + 60);
            check(r.ram(pay.zReelCase) >= 1, tag + ": the automatic reel does not advance");
            pressKernel(r, 0x09);   // stop
            check(r.ram(pay.zAuto) == 0, tag + ": TAB does not stop the automatic reel");
            pressKernel(r, 'M');                         // on to M20 by its name
            pressKernel(r, '2');
            r.key('0');
            const Pattern& m20 = pay.patterns[i + 1];
            check(waitText(r, m20.id + " ", 0), n + " " + m20.id + ": the text screen never came");
            shot(r, shotTag(cfg), "M20");
            if (cfg.adapter)
                check(r.core->rgbDhgrMode() == pom2::RgbDhgrMode::Color140, n + " M20: adapter not in COL140");
            ++i;
        }
        if (failures > 20) return;
    }

    // The opt-in serial test on the PAL //c without adapter: T on R2.
    if (!cfg.adapter && cfg.timing == pom2::VideoTiming::PAL && !plus) {
        pressIdle(r, 0x1B);
        pressIdle(r, 'R');
        r.key('2');
        check(waitText(r, "R2 ", 0), n + ": R2 never came");
        const uint8_t cmd0 = r.core->read(0xC0AA), ctl0 = r.core->read(0xC0AB);
        r.serialOptIn = true;
        r.key('T');
        r.runFrames(400);
        check(r.ram(pay.addr.at("ser_done")) == 1, n + ": the serial test did not finish");
        check(r.core->read(0xC0AA) == cmd0 && r.core->read(0xC0AB) == ctl0, n + ": serial registers not restored");
        int sends = 0;
        for (const auto& e : r.log) sends += e.w && e.a == 0xC0A8;
        check(sends == 4000, n + ": " + std::to_string(sends) + " bytes sent, 4000 expected");
        r.serialOptIn = false;
    }
    // The frame counter (R3) on the adapter machine: 300 frames.
    if (cfg.adapter) {
        pressIdle(r, 0x1B);
        pressIdle(r, 'R');
        r.key('3');
        check(waitText(r, "R3 ", 0), n + ": R3 never came");
        r.key('H');
        r.runFrames(40);
        const uint16_t bcd = pay.addr.at("cnt_bcd");
        auto count = [&]() {
            int v = 0;
            for (int k = 3; k >= 0; --k) {
                const uint8_t b = r.ram(uint16_t(bcd + k));
                v = v * 100 + (b >> 4) * 10 + (b & 15);
            }
            return v;
        };
        const int c0 = count();
        r.runFrames(300);
        const int c1 = count();
        check(c1 - c0 >= 299 && c1 - c0 <= 301, n + ": the frame counter counted " + std::to_string(c1 - c0) +
                                                    " in 300 frames");
        r.key(0x1B);
        r.runFrames(60);
    }

    // Contents page: the adapter in COL140, the VBL interrupt disarmed.
    r.key(0x1B);
    r.runFrames(60);
    check(r.ram(INLIST) == 1, n + ": ESC does not open the contents page");
    check((r.core->read(0xC041) & 0x80) == 0, n + ": the VBL interrupt is still armed");
    if (cfg.adapter)
        check(r.core->rgbDhgrMode() == pom2::RgbDhgrMode::Color140, n + ": adapter not left in COL140");
    // Typed at a normal pace (four frames apart, no wait for any picture):
    // "P" "1" "9" is P19, not P9 — the disk waits for a second digit
    // (screens.s show_wait) before drawing.
    {
        int p19 = -1;
        for (size_t k = 0; k < pay.patterns.size(); ++k)
            if (pay.patterns[k].id == "P19") p19 = static_cast<int>(k);
        for (const char k : { 'P', '1', '9' }) {
            r.key(static_cast<uint8_t>(k));
            r.runFrames(4);
        }
        for (int i = 0; i < 600 && r.ram(ST_RUN) != 1; ++i) r.runFrames(1);
        check(p19 >= 0 && r.ram(ST_CUR) == p19, n + ": P 1 9 typed at a normal pace does not reach P19");
        r.key(0x1B);
        r.runFrames(60);
        check(r.ram(INLIST) == 1, n + ": ESC after P19 does not open the contents page");
    }
    if (plus) {
        r.key('Q');
        r.runFrames(60);
        check(r.core->cpuSpeedMultiplier() > 3.0, n + ": Q did not give the //c Plus its speed back");
    }
    // Ctrl-Reset: the ROM jumps through $03F2 to the contents page; a //c
    // Plus, sped up by its reset, is slowed down again.
    r.core->softReset();
    for (int i = 0; i < 300 && !(r.ram(INLIST) == 1 && idleOnText(r)); ++i) r.runFrames(1);
    check(r.ram(INLIST) == 1 && idleOnText(r), n + ": Ctrl-Reset does not come back to the contents page");
    check((r.core->read(0xC041) & 0x80) == 0, n + ": the VBL interrupt is armed after Ctrl-Reset");
    if (plus) check(r.core->cpuSpeedMultiplier() < 1.01, n + ": not slowed down again after Ctrl-Reset");
    if (cfg.adapter)
        check(r.core->rgbDhgrMode() == pom2::RgbDhgrMode::Color140, n + ": adapter not in COL140 after Ctrl-Reset");
    check(r.c02x == (rom255 ? 0 : 2), n + ": " + std::to_string(r.c02x) + " accesses to $C020-$C02F");
    for (const auto& e : r.ioErrors) check(false, n + ": forbidden I/O: " + e);
    check(!r.core->diskBeingWritten(0), n + ": the drive is writing");
}

}  // namespace

int main(int argc, char** argv)
{
    std::string shots;
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--shots") shots = argv[i + 1];
    gShots = shots;
    const std::string bin = findFile("tools/calibration/calib_iic_payload.bin");
    if (bin.empty()) {
        std::fprintf(stderr, "missing tools/calibration/calib_iic_payload.bin\n");
        return 1;
    }
    Payload pay;
    pay.bytes = readFile(bin);
    if (!decode(pay)) {
        std::fprintf(stderr, "calib_iic_payload.bin: not a //c calibration payload\n");
        return 1;
    }
    check(pay.patterns.size() == 78 && pay.patterns[0].id == "M1", "78 screens, M1 first");
    check(pay.reel.size() == 24, "24 reel cases");
    std::vector<uint8_t> sectors;
    std::string refusal;
    pom2::diskbuild::DirectBootSpec spec;
    spec.loadAddress = kLoad;
    spec.entryAddress = kEntry;
    if (!pom2::diskbuild::directBoot(pay.bytes, spec, sectors, refusal)) {
        std::fprintf(stderr, "directBoot: %s\n", refusal.c_str());
        return 1;
    }
    const fs::path dir = pom2test::tempDir() / "pom2_calibration_disk_iic_test";
    fs::create_directories(dir);
    const std::string disk = (dir / "calib_iic.dsk").string();
    std::ofstream(disk, std::ios::binary)
        .write(reinterpret_cast<const char*>(sectors.data()), std::streamsize(sectors.size()));

    const Config configs[] = {
        { "//c PAL + Chat Mauve", pom2::Machine::AppleIIc, pom2::VideoTiming::PAL, "roms/apple2c-32Kv0.rom", true },
        { "//c PAL", pom2::Machine::AppleIIc, pom2::VideoTiming::PAL, "roms/apple2c-32Kv0.rom", false },
        { "//c NTSC ROM 255", pom2::Machine::AppleIIc, pom2::VideoTiming::NTSC, "roms/apple2c-16K.rom", false },
        { "//c Plus", pom2::Machine::AppleIIcPlus, pom2::VideoTiming::NTSC, "roms/apple2cp.rom", false },
    };
    int ran = 0;
    for (const auto& c : configs) {
        if (findFile(c.rom).empty()) {
            std::printf("SKIP: %s (no %s)\n", c.name, c.rom);
            continue;
        }
        ++ran;
        runConfig(c, pay, disk, shots);
        std::printf("%s: %s\n", c.name, failures ? "FAILED" : "ok");
        if (failures) break;
    }
    check(readFile(disk) == sectors, "the disk file changed");
    std::error_code ec;
    fs::remove_all(dir, ec);
    if (ran == 0) return 77;
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("calibration disk //c: %zu screens, every access on its declared cycle\n", pay.patterns.size());
    return 0;
}
