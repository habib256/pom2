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

// Display golden-hash oracle — Phase 0 regression net for the display
// reorganization (CLAUDE.md "layers d'effets" refactor).
//
// Purpose: freeze the EXACT current output of every CPU decode path so a
// mechanical refactor (factoring shared decoders, splitting HiResMode into
// pipeline+effect layers) can be proven byte-for-byte behaviour-preserving.
// This is the oracle the refactor leans on — if a hash changes unexpectedly
// during Phases 1-2, a decoder was altered, not just moved.
//
// What it covers: the cross product of
//   scenes  = {real-ROM text40/text80 with ALTCHAR off/on,
//              fallback text40, text80, lores, lores+mixed, hgr, hgr+mixed,
//              dhgr, dhgr+mixed, dlgr, dlgr+mixed, text40 flash-phase,
//              text40 page2, hgr page2, hgr 80STORE+page2 (must equal the
//              page-1 hash — [B] Sather IIe Table 5.1), hgr+AN3 (rev-0 bit-7 mask),
//              hgr 80COL+mixed (upscale path)} on a //e, plus {text40,
//              lores, hgr} on a ][+ (the isIIE()==false branches).
//   + the Chat Mauve card: every scene above is rendered with a FÉLINE
//     (the default variant), and a "cm/" block freezes the per-variant
//     decodes — the latch sub-modes on a Féline and a Video-7, the Féline's
//     AN3-off HGR mono vs the Video-7's F/B, the Eve's table IX-1 modes,
//     TXT16 / TXTGREEN — plus the three mixed-mode boundary rows.
//   + PAL beam-raced splits ("pal/split-*", DISPLAY-002): four frames painted
//     as bands by soft switches thrown at named raster positions of a
//     312-line frame — line-edge TEXT/HGR bands, a mid-line TEXT|HGR split
//     over 32 lines, a PAGE2 flip, DHGR/HGR through AN3 — under every
//     pipeline below and the signal. Each is also rendered on NTSC and must
//     match: the script names raster positions, not cycles.
//   modes   = the integer-deterministic colour pipelines:
//              ColorNTSC, ColorCompMedium, ColorComp4Bit, ChatMauveRGB,
//              MonoWhite, MonoGreen, MonoAmber.
//   signal  = the 14.318 MHz composite generator (fillCompositeSignal),
//              hashed once per scene under ColorCompositeOE.
//
// Deliberately EXCLUDED from the golden table: ColorAppleWin's framebuffer.
// Its chromaLut[4][4096] is built from floating-point IIR math at init, so
// the final RGBA8 quantization is host/compiler-FP-dependent and would make
// a baked hash flaky in CI. The AppleWin path is covered two other ways:
//   - its *input* (the composite signal) is golden-hashed here, and
//   - its decode is pinned by applewin_ntsc_smoke_test.
//
// Determinism: every (scene, mode) pair renders into a FRESH Apple2Display
// and a fresh Memory, so frameCounter — derived from Memory's cycleCounter —
// is 0 (flash phase 0) unless the scene parks the clock deliberately
// (sText40Flash), persistence/AppleWin history are clear, and iteration
// order is irrelevant. ColorCompositeOECpu's framebuffer is excluded for
// the same FP reason as ColorAppleWin; its input signal is hashed. All hashed outputs are pure integer
// math (LUTs, palettes, bit ops) → stable across platforms.
//
// Regenerating goldens (after an INTENTIONAL decode change):
//   POM2_GOLDEN_RECORD=1 build/tests/test_display_golden
// then paste the printed table over kGolden[] below.
//
// Looking at a line instead of a hash (the per-dot RGB dump the Chat Mauve
// plan asks for, so a rule is argued from pixels, not from a sentence):
//   POM2_GOLDEN_DUMP=cm/dhgr-mixed-boundary:1 build/tests/test_display_golden
// prints that entry's scanline 1 as one hex RGB word per dot (560 or 280).

#include "Apple2Display.h"
#include "CpuClock.h"
#include "LeChatMauveCard.h"
#include "Memory.h"
#include "Sha256.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace {

// ── FNV-1a 64-bit over a raw byte span ───────────────────────────────────
uint64_t fnv1a(const void* data, size_t n)
{
    const auto* p = static_cast<const uint8_t*>(data);
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628257ull;
    }
    return h;
}

// ── Soft-switch addresses (mirror dhgr_render_smoke_test) ─────────────────
constexpr uint16_t IIE_80COL_OFF = 0xC00C;
constexpr uint16_t IIE_80COL_ON  = 0xC00D;
constexpr uint16_t SET_TEXT      = 0xC051;
constexpr uint16_t CLR_TEXT      = 0xC050;
constexpr uint16_t SET_MIXED     = 0xC053;
constexpr uint16_t CLR_MIXED     = 0xC052;
constexpr uint16_t SET_PAGE1     = 0xC054;
constexpr uint16_t SET_HIRES     = 0xC057;
constexpr uint16_t CLR_HIRES     = 0xC056;
constexpr uint16_t DHIRES_ON     = 0xC05E;
constexpr uint16_t DHIRES_OFF    = 0xC05F;

// Deterministic, content-rich pattern for a memory address. Spreads bits
// across the byte so HGR artifact decode, lo-res nibbles and text glyph
// ranges (normal/inverse/flash) all get exercised.
uint8_t patByte(uint32_t addr, uint32_t salt)
{
    uint32_t v = addr * 2654435761u + salt * 40503u;
    v ^= v >> 15;
    return static_cast<uint8_t>(v & 0xFFu);
}

void fillMain(Memory& mem, uint16_t lo, uint16_t hi, uint32_t salt)
{
    for (uint32_t a = lo; a < hi; ++a)
        mem.memWrite(static_cast<uint16_t>(a), patByte(a, salt));
}

void fillAux(Memory& mem, uint16_t lo, uint16_t hi, uint32_t salt)
{
    uint8_t* aux = mem.auxDataMutable();
    for (uint32_t a = lo; a < hi; ++a)
        aux[a] = patByte(a, salt);
}

// Bring every relevant soft switch to a known baseline, then let each scene
// flip only what it needs. NOTE: the $C00x IIe paging switches (80COL) only
// respond to WRITES on a //e (Memory.cpp:892 gates iieHandleSoftSwitch on
// isWrite); the $C05x display switches respond to reads. Drive each via its
// real access type or the soft switch silently no-ops.
void baseline(Memory& mem)
{
    mem.memRead(CLR_TEXT);
    mem.memRead(CLR_MIXED);
    mem.memRead(SET_PAGE1);
    mem.memRead(CLR_HIRES);
    mem.memWrite(IIE_80COL_OFF, 0);
    mem.memRead(DHIRES_OFF);
}

// CI fetches this exact dump through tools/test_media.sha256. An override
// permits checking missing/corrupt-media failures without touching the fixture.
std::string characterRomPath()
{
    if (const char* p = std::getenv("POM2_GOLDEN_CHAR_ROM")) return p;
    return std::string(POM2_TEST_SOURCE_DIR) + "/roms/apple2e_char.rom";
}

std::vector<uint8_t> checkedCharacterRom()
{
    std::ifstream in(characterRomPath(), std::ios::binary);
    const std::vector<uint8_t> raw((std::istreambuf_iterator<char>(in)), {});
    if (raw.size() != 4096 || pom2::sha256Hex(raw.data(), raw.size()) !=
            "52c3b87900ac939f6525402cab1ccfd8f8259290fc6df54da48fb4c98ae3ed0f") {
        std::fprintf(stderr, "display golden: missing/corrupt Enhanced character ROM: %s\n"
                     "Fetch the pinned fixture with python3 tools/fetch_test_media.py\n",
                     characterRomPath().c_str());
        return {};
    }
    return raw;
}

// Each bank contains every screen code, in different cells. Derive expected
// codes from row/column rather than reading the renderer's memory addresses.
uint8_t romScreenCode(int row, int col, bool aux)
{
    return static_cast<uint8_t>(row * 40 + col + (aux ? 73 : 0));
}

void realRomText(Memory& mem, bool eighty, bool alternate)
{
    baseline(mem);
    mem.memRead(SET_TEXT);
    mem.memWrite(eighty ? IIE_80COL_ON : IIE_80COL_OFF, 0);
    mem.memWrite(alternate ? 0xC00F : 0xC00E, 0);
    if (!mem.loadCharRom(characterRomPath().c_str())) std::abort();
    for (int row = 0; row < 24; ++row) {
        const uint16_t base = 0x400 + (row % 8) * 128 + (row / 8) * 40;
        for (int col = 0; col < 40; ++col) {
            mem.memWrite(base + col, romScreenCode(row, col, false));
            mem.auxDataMutable()[base + col] = romScreenCode(row, col, true);
        }
    }
}

void sRom40(Memory& m) { realRomText(m, false, false); }
void sRom40Alt(Memory& m) { realRomText(m, false, true); }
void sRom80(Memory& m) { realRomText(m, true, false); }
void sRom80Alt(Memory& m) { realRomText(m, true, true); }

// [C] Enhanced 342-0265-A dump, pinned above: raw rows are active-low,
// bit 0 at the left. This oracle indexes RAW file bytes, independently of
// Memory's normalisation and the renderer's shared glyphRows7 helper.
// $40-$7F: FLASH aliases inverse uppercase with ALTCHAR off; with ALTCHAR
// on, $40-$5F address MouseText and $60-$7F inverse lowercase ($E0-$FF).
int checkRomPixels(const std::vector<uint8_t>& raw)
{
    for (bool eighty : {false, true}) for (bool alternate : {false, true})
        for (int phase = 0; phase != 2; ++phase) {
            Memory mem;
            mem.setIIEMode(true);
            realRomText(mem, eighty, alternate);
            mem.setCycleCounter(phase * 16ull * 65 * 262);
            // Synchronous test bracket describes the configured frame after
            // moving the clock, rather than the unpublished power-on state.
            mem.beginVideoEventFrame();
            Apple2Display disp;
            disp.setAuxMemory(mem.auxData());
            disp.setHiResMode(Apple2Display::HiResMode::MonoWhite);
            disp.render(mem);
            const int width = eighty ? 560 : 280;
            if (disp.width() != width || disp.height() != 192) return 1;
            const auto* pixels = disp.pixels();
            for (int row = 0; row < 24; ++row)
                for (int cell = 0; cell < (eighty ? 80 : 40); ++cell) {
                    const uint8_t code = romScreenCode(row, eighty ? cell / 2 : cell,
                                                       eighty && cell % 2 == 0);
                    unsigned glyph = code;
                    unsigned xorMask = 0x7F; // active-low dump to lit dots
                    if (code >= 0x40 && code < 0x80) {
                        if (!alternate) {
                            glyph = code % 64;
                            if (phase) xorMask = 0;
                        } else if (code >= 0x60) {
                            glyph = code + 128;
                            xorMask = 0; // inverse lowercase
                        }
                    }
                    for (int y = 0; y < 8; ++y) for (int x = 0; x < 7; ++x) {
                        const bool lit = ((raw[glyph * 8 + y] ^ xorMask) >> x) & 1;
                        const uint32_t expected = lit ? 0xFFFFFFFFu : 0xFF000000u;
                        if (pixels[(row * 8 + y) * width + cell * 7 + x] != expected) {
                            std::fprintf(stderr, "ROM pixel mismatch: %dcol ALTCHAR=%d phase=%d "
                                         "code=$%02X cell=%d,%d dot=%d,%d\n",
                                         eighty ? 80 : 40, alternate, phase, code, cell, row, x, y);
                            return 1;
                        }
                    }
                }
        }
    return 0;
}

struct Scene {
    const char* name;
    bool        iie;
    void      (*setup)(Memory&);
};

void sText40(Memory& m) {
    baseline(m); m.memRead(SET_TEXT);
    fillMain(m, 0x0400, 0x0800, 1);
}
void sText80(Memory& m) {
    baseline(m); m.memRead(SET_TEXT); m.memWrite(IIE_80COL_ON, 0);
    fillMain(m, 0x0400, 0x0800, 1); fillAux(m, 0x0400, 0x0800, 2);
}
// 40-col TEXT with DHIRES(AN3) on + 80COL off: triggers the Le Chat Mauve
// foreground/background colour-text path (renderTextChatMauveFgBg) under the
// ChatMauveRGB mode (char from main, fg/bg attr from aux). Other modes just
// render plain 40-col mono text — only the chatmauve hash exercises the path.
void sTextColorCM(Memory& m) {
    baseline(m); m.memRead(SET_TEXT); m.memRead(DHIRES_ON);   // 80COL stays off
    fillMain(m, 0x0400, 0x0800, 1); fillAux(m, 0x0400, 0x0800, 2);
}
void sLoRes(Memory& m) {
    baseline(m);                       // graphics + lo-res
    fillMain(m, 0x0400, 0x0800, 3);
}
void sLoResMixed(Memory& m) {
    baseline(m); m.memRead(SET_MIXED);
    fillMain(m, 0x0400, 0x0800, 3);
}
void sHgr(Memory& m) {
    baseline(m); m.memRead(SET_HIRES);
    fillMain(m, 0x2000, 0x4000, 4);
}
void sHgrMixed(Memory& m) {
    baseline(m); m.memRead(SET_HIRES); m.memRead(SET_MIXED);
    fillMain(m, 0x2000, 0x4000, 4);
    fillMain(m, 0x0400, 0x0800, 1);    // bottom 4 text rows
}
void sDhgr(Memory& m) {
    baseline(m); m.memWrite(IIE_80COL_ON, 0); m.memRead(SET_HIRES); m.memRead(DHIRES_ON);
    fillMain(m, 0x2000, 0x4000, 4); fillAux(m, 0x2000, 0x4000, 5);
}
void sDhgrMixed(Memory& m) {
    baseline(m); m.memWrite(IIE_80COL_ON, 0); m.memRead(SET_HIRES);
    m.memRead(DHIRES_ON); m.memRead(SET_MIXED);
    fillMain(m, 0x2000, 0x4000, 4); fillAux(m, 0x2000, 0x4000, 5);
    fillMain(m, 0x0400, 0x0800, 1); fillAux(m, 0x0400, 0x0800, 2);
}
void sDlgr(Memory& m) {
    baseline(m); m.memWrite(IIE_80COL_ON, 0); m.memRead(DHIRES_ON);
    fillMain(m, 0x0400, 0x0800, 6); fillAux(m, 0x0400, 0x0800, 7);
}
void sDlgrMixed(Memory& m) {
    baseline(m); m.memWrite(IIE_80COL_ON, 0); m.memRead(DHIRES_ON);
    m.memRead(SET_MIXED);
    fillMain(m, 0x0400, 0x0800, 6); fillAux(m, 0x0400, 0x0800, 7);
    fillMain(m, 0x0400, 0x0800, 1); fillAux(m, 0x0400, 0x0800, 2);
}
// FLASH-on phase: park the machine 16 emulated frames in (frameCounter is
// derived from cycleCounter since the host-refresh-pacing fix), flipping
// (frameCounter / 16) & 1 to 1 — $40-$7F text bytes render inverted vs the
// phase-0 text40 hash.
void sText40Flash(Memory& m) {
    baseline(m); m.memRead(SET_TEXT);
    fillMain(m, 0x0400, 0x0800, 1);
    m.setCycleCounter(16ull * 65 * 262);
}
// PAGE2 without 80STORE: the scanner must fetch text page 2 ($0800). Both
// pages get different salts so a wrong page choice changes the hash.
void sText40Page2(Memory& m) {
    baseline(m); m.memRead(SET_TEXT); m.memRead(0xC055 /*SET_PAGE2*/);
    fillMain(m, 0x0400, 0x0800, 1); fillMain(m, 0x0800, 0x0C00, 8);
}
void sHgrPage2(Memory& m) {
    baseline(m); m.memRead(SET_HIRES); m.memRead(0xC055);
    fillMain(m, 0x2000, 0x4000, 4); fillMain(m, 0x4000, 0x6000, 9);
}
// 80STORE + PAGE2: [B] Sather IIe pp. 5-7/5-8, Table 5.1 — 80STORE hijacks PAGE2 into an aux
// bank-select, so the scanner must STAY on page 1 (same fetch as sHgr, but
// through the videoHgrPage2 gate; page 2 holds decoy data).
void sHgr80StorePage2(Memory& m) {
    baseline(m); m.memRead(SET_HIRES);
    // Fill BEFORE flipping 80STORE: with 80STORE+HIRES on, $2000-$3FFF
    // writes land in AUX page 1 (that's the switch's whole job) and the
    // scanner would then see zeros.
    fillMain(m, 0x2000, 0x4000, 4); fillMain(m, 0x4000, 0x6000, 9);
    m.memWrite(0xC001, 0 /*80STORE on*/); m.memRead(0xC055);
}
// IIe rev-0 DHIRES quirk: AN3 on + 80COL OFF in plain HGR suppresses the
// bit-7 half-dot delay (MAME bit7_mask). Pins the signal path's mask too —
// the 2026-07-12 paintHgr fix (composite disagreed with the LUT modes)
// would have been caught by this scene.
void sHgrAn3(Memory& m) {
    baseline(m); m.memRead(SET_HIRES); m.memRead(DHIRES_ON);  // 80COL off
    fillMain(m, 0x2000, 0x4000, 4);
}
// HGR with per-byte fg/bg colour pairs in aux — the Eve HGR Duochrome
// source data (only decoded when the card's duochrome toggle is on).
void sHgrDuo(Memory& m) {
    baseline(m); m.memRead(SET_HIRES);
    fillMain(m, 0x2000, 0x4000, 4); fillAux(m, 0x2000, 0x4000, 10);
}
// The same data with AN3 on (DHIRES) and 80COL off — the Video-7's F/B HGR
// state (MAME hgr_update rgb fg/bg gate), the Féline's monochrome state.
void sHgrDuoAn3(Memory& m) {
    sHgrDuo(m); m.memRead(DHIRES_ON);
}
// 40-col text with colour attributes in aux, 80COL off, AN3 untouched — the
// Eve's TXT16 state (no AN3 condition; the BASIC recipe never touches it).
void sText40Aux(Memory& m) {
    baseline(m); m.memRead(SET_TEXT);
    fillMain(m, 0x0400, 0x0800, 1); fillAux(m, 0x0400, 0x0800, 2);
}
// Mixed-DHGR boundary rows (chatmauve_dot_rules spells the dots out): row 0
// aligned, row 1 colour→BW cut, row 2 BW→colour repeat of a 1, row 3 repeat
// of a 0; the rest of the page is the usual pattern noise.
void sDhgrMixBoundary(Memory& m) {
    sDhgr(m);
    auto put = [&](int y, int col, uint8_t a, uint8_t mn) {
        const uint16_t addr = static_cast<uint16_t>(0x2000 + 0x400 * (y & 7)
            + 0x80 * ((y >> 3) & 7) + 0x28 * (y >> 6) + col);
        m.auxDataMutable()[addr] = a; m.memWrite(addr, mn);
    };
    for (int y = 0; y < 4; ++y) for (int c = 0; c < 40; ++c) put(y, c, 0, 0);
    put(0, 0, 0x8A, 0xFE); put(0, 1, 0x80, 0x80);
    put(1, 0, 0xFF, 0x06);
    put(2, 0, 0x40, 0xFF); put(2, 1, 0x80, 0x80);
    put(3, 0, 0x3F, 0xFF); put(3, 1, 0x80, 0x80);
}
// 80COL + HIRES + MIXED without DHGR: single-HGR graphics with an 80-col
// text band → the upscaleFrameToFrame80 path (280-wide graphics doubled
// into the 560-wide frame80).
void sHgr80ColMixed(Memory& m) {
    baseline(m); m.memWrite(IIE_80COL_ON, 0); m.memRead(SET_HIRES);
    m.memRead(SET_MIXED);                     // DHIRES stays off
    fillMain(m, 0x2000, 0x4000, 4);
    fillMain(m, 0x0400, 0x0800, 1); fillAux(m, 0x0400, 0x0800, 2);
}

const Scene kScenes[] = {
    { "iie/rom40", true, sRom40 },
    { "iie/rom40alt", true, sRom40Alt },
    { "iie/rom80", true, sRom80 },
    { "iie/rom80alt", true, sRom80Alt },
    { "iie/text40",     true,  sText40    },
    { "iie/text80",     true,  sText80    },
    { "iie/textcolorcm",true,  sTextColorCM},
    { "iie/lores",      true,  sLoRes     },
    { "iie/loresmixed", true,  sLoResMixed},
    { "iie/hgr",        true,  sHgr       },
    { "iie/hgrmixed",   true,  sHgrMixed  },
    { "iie/dhgr",       true,  sDhgr      },
    { "iie/dhgrmixed",  true,  sDhgrMixed },
    { "iie/dlgr",       true,  sDlgr      },
    { "iie/dlgrmixed",  true,  sDlgrMixed },
    { "iie/text40flash",true,  sText40Flash },
    { "iie/text40page2",true,  sText40Page2 },
    { "iie/hgrpage2",   true,  sHgrPage2  },
    { "iie/hgr80store2",true,  sHgr80StorePage2 },
    { "iie/hgran3",     true,  sHgrAn3    },
    { "iie/hgr80colmix",true,  sHgr80ColMixed },
    { "ii+/text40",     false, sText40    },
    { "ii+/lores",      false, sLoRes     },
    { "ii+/hgr",        false, sHgr       },
};

struct ModeEntry {
    Apple2Display::HiResMode m;
    const char* tag;
};
const ModeEntry kModes[] = {
    { Apple2Display::HiResMode::ColorNTSC,       "ntsc"     },
    { Apple2Display::HiResMode::ColorCompMedium, "medium"   },
    { Apple2Display::HiResMode::ColorComp4Bit,   "4bit"     },
    { Apple2Display::HiResMode::ChatMauveRGB,    "chatmauve"},
    { Apple2Display::HiResMode::MonoWhite,       "monowhite"},
    { Apple2Display::HiResMode::MonoGreen,       "monogreen"},
    { Apple2Display::HiResMode::MonoAmber,       "monoamber"},
};

// ── PAL beam-raced splits (DISPLAY-002) ───────────────────────────────────
// A frame painted as bands: soft switches thrown at a named raster position
// (line, horizontal cycle) of a 312-line frame. Until 2026-11-17 this path
// had behavioural coverage only (display_dirty_skip compares two renders of
// the same split; it cannot see both being wrong the same way).
//
// The script names RASTER positions, and the cycle each one falls on is
// derived from the standard's own frame length. So the same script run on
// NTSC must paint the same visible picture — main() checks that equality on
// every pin — while the splits are thrown in the THIRD frame, where a
// 262-line reading of a PAL cycle count lands 100 lines away.
struct SplitStep {
    int      line;     // 0..191 visible, counted from the frame start
    int      hpos;     // 0..64; the 40-byte window opens at 25
    uint16_t addr;
    bool     write;    // $C00x needs a write, $C05x answers a read
};

void sSplitTextBase(Memory& m) {        // TEXT on, HIRES armed underneath
    baseline(m); m.memRead(SET_HIRES); m.memRead(SET_TEXT);
    fillMain(m, 0x0400, 0x0800, 1); fillMain(m, 0x2000, 0x4000, 4);
}
void sSplitTwoPages(Memory& m) {        // HGR page 1 shown, page 2 differs
    baseline(m); m.memRead(SET_HIRES);
    fillMain(m, 0x2000, 0x4000, 4); fillMain(m, 0x4000, 0x6000, 9);
}

std::vector<SplitStep> splitBands()     // HGR / TEXT / HGR, on line edges
{
    return { { 64, 0, SET_TEXT, false }, { 128, 0, CLR_TEXT, false } };
}
std::vector<SplitStep> splitMidline()   // 32 lines: text left, HGR right
{
    std::vector<SplitStep> v;
    for (int line = 80; line < 112; ++line) {
        v.push_back({ line, 45, CLR_TEXT, false });   // inside the window
        v.push_back({ line, 64, SET_TEXT, false });   // line's last cycle
    }
    return v;
}
std::vector<SplitStep> splitPageFlip()  // page 1 above, page 2 below
{
    return { { 96, 0, 0xC055, false } };
}
std::vector<SplitStep> splitDhgrAn3()   // DHGR / HGR, then DHGR again mid-line
{
    return { { 72, 0, DHIRES_OFF, false }, { 150, 40, DHIRES_ON, false } };
}

struct SplitScene {
    const char*            name;
    void                 (*setup)(Memory&);
    std::vector<SplitStep> (*steps)();
};
const SplitScene kSplitScenes[] = {
    { "pal/split-bands",    sHgr,           splitBands    },
    { "pal/split-midline",  sSplitTextBase, splitMidline  },
    { "pal/split-pageflip", sSplitTwoPages, splitPageFlip },
    { "pal/split-dhgr-an3", sDhgr,          splitDhgrAn3  },
};

// Renders one split scene; returns false when the frame reached the display
// with no video event (the split path would then not have run at all).
bool renderSplit(const SplitScene& sc, VideoStandard vs,
                 Apple2Display::HiResMode mode, bool signal, uint64_t* hash)
{
    Memory mem;
    mem.setIIEMode(true);
    mem.setVideoStandard(vs);
    sc.setup(mem);
    const int frameCycles = 65 * pom2VideoTiming(vs).scanlinesPerFrame;
    mem.advanceCycles(2 * frameCycles);          // the splits go in frame 2
    int at = 0;
    for (const SplitStep& st : sc.steps()) {
        const int target = st.line * 65 + st.hpos;
        mem.advanceCycles(target - at);
        at = target;
        if (st.write) mem.memWrite(st.addr, 0);
        else          mem.memRead(st.addr);
    }
    // Events are published to the display at the frame boundary only.
    mem.advanceCycles(frameCycles - at);
    if (mem.takeVideoEvents().empty()) return false;

    Apple2Display disp;
    disp.setAuxMemory(mem.auxData());
    LeChatMauveCard chat;
    disp.setChatMauveCard(&chat);
    disp.setHiResMode(mode);
    disp.render(mem);
    if (signal) {
        if (!disp.signalProduced()) return false;
        *hash = fnv1a(disp.signal(),
                      static_cast<size_t>(disp.signalWidth()) * disp.signalHeight());
    } else {
        *hash = fnv1a(disp.pixels(),
                      static_cast<size_t>(disp.width()) * disp.height() * sizeof(uint32_t));
    }
    return true;
}

// ── Golden table (host-independent integer paths) ─────────────────────────
// Populated by POM2_GOLDEN_RECORD=1 — see file header.
const std::map<std::string, uint64_t> kGolden = {
    { "iie/rom40/ntsc", 0xe53026703ecd0b5cULL },
    { "iie/rom40/medium", 0xe53026703ecd0b5cULL },
    { "iie/rom40/4bit", 0xe53026703ecd0b5cULL },
    { "iie/rom40/chatmauve", 0xe53026703ecd0b5cULL },
    { "iie/rom40/monowhite", 0xe53026703ecd0b5cULL },
    { "iie/rom40/monogreen", 0xf3b27a73420b2f5cULL },
    { "iie/rom40/monoamber", 0x3422e259c9988e4cULL },
    { "iie/rom40/signal", 0x08bb456e619321e3ULL },
    { "iie/rom40alt/ntsc", 0xd13c8d0dabb9475cULL },
    { "iie/rom40alt/medium", 0xd13c8d0dabb9475cULL },
    { "iie/rom40alt/4bit", 0xd13c8d0dabb9475cULL },
    { "iie/rom40alt/chatmauve", 0xd13c8d0dabb9475cULL },
    { "iie/rom40alt/monowhite", 0xd13c8d0dabb9475cULL },
    { "iie/rom40alt/monogreen", 0x073919875d2fb75cULL },
    { "iie/rom40alt/monoamber", 0x3791a008ed90b84cULL },
    { "iie/rom40alt/signal", 0xb6b0411652daf1e3ULL },
    { "iie/rom80/ntsc", 0xaac194c92bda895cULL },
    { "iie/rom80/medium", 0xaac194c92bda895cULL },
    { "iie/rom80/4bit", 0xaac194c92bda895cULL },
    { "iie/rom80/chatmauve", 0xaac194c92bda895cULL },
    { "iie/rom80/monowhite", 0xaac194c92bda895cULL },
    { "iie/rom80/monogreen", 0x7ab0b70979e6445cULL },
    { "iie/rom80/monoamber", 0x4d4fed1bd24085ccULL },
    { "iie/rom80/signal", 0x035f63a1bb971e9cULL },
    { "iie/rom80alt/ntsc", 0x65e7cc3615a91d83ULL },
    { "iie/rom80alt/medium", 0x65e7cc3615a91d83ULL },
    { "iie/rom80alt/4bit", 0x65e7cc3615a91d83ULL },
    { "iie/rom80alt/chatmauve", 0x65e7cc3615a91d83ULL },
    { "iie/rom80alt/monowhite", 0x65e7cc3615a91d83ULL },
    { "iie/rom80alt/monogreen", 0x7f60e937eed4f483ULL },
    { "iie/rom80alt/monoamber", 0xe78e151c0a4e5e03ULL },
    { "iie/rom80alt/signal", 0x74892bb0c1271d63ULL },
    { "iie/text40/ntsc", 0xe52e00a110661d5cULL },
    { "iie/text40/medium", 0xe52e00a110661d5cULL },
    { "iie/text40/4bit", 0xe52e00a110661d5cULL },
    { "iie/text40/chatmauve", 0xe52e00a110661d5cULL },
    { "iie/text40/monowhite", 0xe52e00a110661d5cULL },
    { "iie/text40/monogreen", 0x36f9b05ad1a6645cULL },
    { "iie/text40/monoamber", 0x97b2c9080ee524ccULL },
    { "iie/text40/signal", 0xb400e70e67c2d8a3ULL },
    { "iie/text80/ntsc", 0x92228854875d5983ULL },
    { "iie/text80/medium", 0x92228854875d5983ULL },
    { "iie/text80/4bit", 0x92228854875d5983ULL },
    { "iie/text80/chatmauve", 0x92228854875d5983ULL },
    { "iie/text80/monowhite", 0x92228854875d5983ULL },
    { "iie/text80/monogreen", 0x8945e92b00312083ULL },
    { "iie/text80/monoamber", 0x420ee7c7ce803e03ULL },
    { "iie/text80/signal", 0xf05e8bcdb85a9003ULL },
    { "iie/textcolorcm/ntsc", 0xe52e00a110661d5cULL },
    { "iie/textcolorcm/medium", 0xe52e00a110661d5cULL },
    { "iie/textcolorcm/4bit", 0xe52e00a110661d5cULL },
    { "iie/textcolorcm/chatmauve", 0xe52e00a110661d5cULL },
    { "iie/textcolorcm/monowhite", 0xe52e00a110661d5cULL },
    { "iie/textcolorcm/monogreen", 0x36f9b05ad1a6645cULL },
    { "iie/textcolorcm/monoamber", 0x97b2c9080ee524ccULL },
    { "iie/textcolorcm/signal", 0xb400e70e67c2d8a3ULL },
    { "iie/lores/ntsc", 0x85abcadd1bb83d83ULL },
    { "iie/lores/medium", 0x85abcadd1bb83d83ULL },
    { "iie/lores/4bit", 0x85abcadd1bb83d83ULL },
    { "iie/lores/chatmauve", 0x8d0186e8f57a1183ULL },
    { "iie/lores/monowhite", 0xdef4530922d5f383ULL },
    { "iie/lores/monogreen", 0x784a2da00d18d583ULL },
    { "iie/lores/monoamber", 0x0792e3401ddb2a83ULL },
    { "iie/lores/signal", 0x7aab3d2b6d9e0d83ULL },
    { "iie/loresmixed/ntsc", 0x31678273e3705d83ULL },
    { "iie/loresmixed/medium", 0x31678273e3705d83ULL },
    { "iie/loresmixed/4bit", 0x31678273e3705d83ULL },
    { "iie/loresmixed/chatmauve", 0xae0b7028043c4d03ULL },
    { "iie/loresmixed/monowhite", 0xab68dcef1d74b783ULL },
    { "iie/loresmixed/monogreen", 0xe9876422a8f1cd83ULL },
    { "iie/loresmixed/monoamber", 0x95d05df831444283ULL },
    { "iie/loresmixed/signal", 0x94644b19d9998143ULL },
    { "iie/hgr/ntsc", 0xac4e9dd561ff842eULL },
    { "iie/hgr/medium", 0xde163ccdc0549453ULL },
    { "iie/hgr/4bit", 0xdaa49b394af842f7ULL },
    { "iie/hgr/chatmauve", 0x76532555dacde903ULL },
    { "iie/hgr/monowhite", 0x80164249328fbb83ULL },
    { "iie/hgr/monogreen", 0xcea0b2b1ca6d8003ULL },
    { "iie/hgr/monoamber", 0xff828e9b415ef743ULL },
    { "iie/hgr/signal", 0x22b8536ef74be443ULL },
    { "iie/hgrmixed/ntsc", 0xbcf393d2cc7d5e35ULL },
    { "iie/hgrmixed/medium", 0x93a2347510aa1e47ULL },
    { "iie/hgrmixed/4bit", 0x4df8f06ad6b167b5ULL },
    { "iie/hgrmixed/chatmauve", 0x83d48af6ec89b603ULL },
    { "iie/hgrmixed/monowhite", 0xb949edfdf699b783ULL },
    { "iie/hgrmixed/monogreen", 0x7aed288d72edae83ULL },
    { "iie/hgrmixed/monoamber", 0x16f1fb12804b4903ULL },
    { "iie/hgrmixed/signal", 0x0e6b28a5cbcb9403ULL },
    { "iie/dhgr/ntsc", 0xe15f3fd7367fd274ULL },
    { "iie/dhgr/medium", 0x809d733fa27113acULL },
    { "iie/dhgr/4bit", 0xcb30bb5f5eb7741cULL },
    { "iie/dhgr/chatmauve", 0xe79241dc25a4ff83ULL },
    { "iie/dhgr/monowhite", 0xaae75d8da1df975cULL },
    { "iie/dhgr/monogreen", 0x3b3375014660335cULL },
    { "iie/dhgr/monoamber", 0xda582fcff14d474cULL },
    { "iie/dhgr/signal", 0x7b1f97d3d0debbbcULL },
    { "iie/dhgrmixed/ntsc", 0x788dad062d9acde7ULL },
    { "iie/dhgrmixed/medium", 0x74bd1d2f35e6e338ULL },
    { "iie/dhgrmixed/4bit", 0xbf4bd35173089669ULL },
    { "iie/dhgrmixed/chatmauve", 0x4e6b2a194f45dc5cULL },
    { "iie/dhgrmixed/monowhite", 0x3dc6db18f17e6583ULL },
    { "iie/dhgrmixed/monogreen", 0xeaa1dd23f5c9c783ULL },
    { "iie/dhgrmixed/monoamber", 0xe9fed0f81687ac83ULL },
    { "iie/dhgrmixed/signal", 0x1b7bcddd28f80083ULL },
    { "iie/dlgr/ntsc", 0xaeca3b338c835183ULL },
    { "iie/dlgr/medium", 0xaeca3b338c835183ULL },
    { "iie/dlgr/4bit", 0xaeca3b338c835183ULL },
    { "iie/dlgr/chatmauve", 0xd626c190c1eb4d03ULL },
    { "iie/dlgr/monowhite", 0x98ec347af6668f83ULL },
    { "iie/dlgr/monogreen", 0xc5bdbdee79f9bc83ULL },
    { "iie/dlgr/monoamber", 0xd736a35b32917503ULL },
    { "iie/dlgr/signal", 0xd506811847d2da83ULL },
    { "iie/dlgrmixed/ntsc", 0x653d47675a0c0f5cULL },
    { "iie/dlgrmixed/medium", 0x653d47675a0c0f5cULL },
    { "iie/dlgrmixed/4bit", 0x653d47675a0c0f5cULL },
    { "iie/dlgrmixed/chatmauve", 0x24416c07a10b585cULL },
    { "iie/dlgrmixed/monowhite", 0x7321b3c1ce6b615cULL },
    { "iie/dlgrmixed/monogreen", 0x5bb80a44ebd0a6dcULL },
    { "iie/dlgrmixed/monoamber", 0x07df0d702ba09e8cULL },
    { "iie/dlgrmixed/signal", 0x1845efafd9c16f7cULL },
    { "iie/text40flash/ntsc", 0x66f6c74a226f255cULL },
    { "iie/text40flash/medium", 0x66f6c74a226f255cULL },
    { "iie/text40flash/4bit", 0x66f6c74a226f255cULL },
    { "iie/text40flash/chatmauve", 0x66f6c74a226f255cULL },
    { "iie/text40flash/monowhite", 0x66f6c74a226f255cULL },
    { "iie/text40flash/monogreen", 0x3d9e7e5377b90ddcULL },
    { "iie/text40flash/monoamber", 0x5d78e12ff643d40cULL },
    { "iie/text40flash/signal", 0x4aa9a52a8c578fe3ULL },
    { "iie/text40page2/ntsc", 0xbcfe5151c72e635cULL },
    { "iie/text40page2/medium", 0xbcfe5151c72e635cULL },
    { "iie/text40page2/4bit", 0xbcfe5151c72e635cULL },
    { "iie/text40page2/chatmauve", 0xbcfe5151c72e635cULL },
    { "iie/text40page2/monowhite", 0xbcfe5151c72e635cULL },
    { "iie/text40page2/monogreen", 0xaa1556ecb4ff22dcULL },
    { "iie/text40page2/monoamber", 0x917a90395494208cULL },
    { "iie/text40page2/signal", 0x99989fea2123ff23ULL },
    { "iie/hgrpage2/ntsc", 0x7b9fd686ca6ccd10ULL },
    { "iie/hgrpage2/medium", 0x9fdd83e5a011ed17ULL },
    { "iie/hgrpage2/4bit", 0x9a3395c8fcbf8904ULL },
    { "iie/hgrpage2/chatmauve", 0x751a6ea4fd876b83ULL },
    { "iie/hgrpage2/monowhite", 0x94a9cfcd996da35cULL },
    { "iie/hgrpage2/monogreen", 0x85f208efa4855f5cULL },
    { "iie/hgrpage2/monoamber", 0x92a287e265e5f04cULL },
    { "iie/hgrpage2/signal", 0x7e9cd953cd9b639cULL },
    { "iie/hgr80store2/ntsc", 0xac4e9dd561ff842eULL },
    { "iie/hgr80store2/medium", 0xde163ccdc0549453ULL },
    { "iie/hgr80store2/4bit", 0xdaa49b394af842f7ULL },
    { "iie/hgr80store2/chatmauve", 0x76532555dacde903ULL },
    { "iie/hgr80store2/monowhite", 0x80164249328fbb83ULL },
    { "iie/hgr80store2/monogreen", 0xcea0b2b1ca6d8003ULL },
    { "iie/hgr80store2/monoamber", 0xff828e9b415ef743ULL },
    { "iie/hgr80store2/signal", 0x22b8536ef74be443ULL },
    { "iie/hgran3/ntsc", 0x26ac5c2231a77e1cULL },
    { "iie/hgran3/medium", 0x1fd6da1a6675a203ULL },
    { "iie/hgran3/4bit", 0xfe77b96a6343a7aaULL },
    { "iie/hgran3/chatmauve", 0x9cae0da6ceb78b83ULL },
    { "iie/hgran3/monowhite", 0x9cae0da6ceb78b83ULL },
    { "iie/hgran3/monogreen", 0xb3ce77e90deedf83ULL },
    { "iie/hgran3/monoamber", 0xd15625c7a582af83ULL },
    { "iie/hgran3/signal", 0x61b68cc1d13d53c3ULL },
    // 2026-12-31: 567 dots wide, the 80 columns 7 dots left of the HGR picture
    // (Apple2Display::noteDoubleResRows); the RGB card too; signal unchanged.
    { "iie/hgr80colmix/ntsc", 0xe4ee6180d9a03cdcULL },
    { "iie/hgr80colmix/medium", 0x1361ad9627fed39cULL },
    { "iie/hgr80colmix/4bit", 0xc7b276170ebb6e9cULL },
    { "iie/hgr80colmix/chatmauve", 0xb943cb50af5678dcULL },
    { "iie/hgr80colmix/monowhite", 0xb0d760136991815cULL },
    { "iie/hgr80colmix/monogreen", 0x828ec4d36275655cULL },
    { "iie/hgr80colmix/monoamber", 0xef9bb6b5b5b83d4cULL },
    { "iie/hgr80colmix/signal", 0xf58dd22c6e491cdcULL },
    { "ii+/text40/ntsc", 0xe52e00a110661d5cULL },
    { "ii+/text40/medium", 0xe52e00a110661d5cULL },
    { "ii+/text40/4bit", 0xe52e00a110661d5cULL },
    { "ii+/text40/chatmauve", 0xe52e00a110661d5cULL },
    { "ii+/text40/monowhite", 0xe52e00a110661d5cULL },
    { "ii+/text40/monogreen", 0x36f9b05ad1a6645cULL },
    { "ii+/text40/monoamber", 0x97b2c9080ee524ccULL },
    { "ii+/text40/signal", 0xb400e70e67c2d8a3ULL },
    { "ii+/lores/ntsc", 0x85abcadd1bb83d83ULL },
    { "ii+/lores/medium", 0x85abcadd1bb83d83ULL },
    { "ii+/lores/4bit", 0x85abcadd1bb83d83ULL },
    { "ii+/lores/chatmauve", 0x8d0186e8f57a1183ULL },
    { "ii+/lores/monowhite", 0xdef4530922d5f383ULL },
    { "ii+/lores/monogreen", 0x784a2da00d18d583ULL },
    { "ii+/lores/monoamber", 0x0792e3401ddb2a83ULL },
    { "ii+/lores/signal", 0x7aab3d2b6d9e0d83ULL },
    // 2026-12-25: the left-edge dot of a ][+ (Apple2Display::hblDot) is the one change.
    { "ii+/hgr/ntsc", 0xf3eacd9da3bf907aULL },
    { "ii+/hgr/medium", 0x798df39367ba9e79ULL },
    { "ii+/hgr/4bit", 0x20f0aa03962cbe31ULL },
    { "ii+/hgr/chatmauve", 0x76532555dacde903ULL },
    { "ii+/hgr/monowhite", 0xdca8124779c51f83ULL },
    { "ii+/hgr/monogreen", 0x8fa826ec0bc42f83ULL },
    { "ii+/hgr/monoamber", 0x9f9d9a6e9ca3f783ULL },
    { "ii+/hgr/signal", 0x0a2a5a9cc165e8c3ULL },
    { "cm/feline/dhgr-bw560", 0xaae75d8da1df975cULL },
    { "cm/feline/dhgr-mixed", 0xd0fc836dc76738c6ULL },
    { "cm/feline/dhgr-160to140", 0xe79241dc25a4ff83ULL },
    { "cm/feline/dhgr-mixed-boundary", 0x7e93f80faaf30ed2ULL },
    { "cm/feline/hgr-an3off-mono", 0x9cae0da6ceb78b83ULL },
    { "cm/feline/textcolor-plain", 0xe52e00a110661d5cULL },
    { "cm/video7/dhgr-mixed", 0xc5a3a9cab441c1ccULL },
    { "cm/video7/dhgr-chunky", 0xd675af8cb842a3fbULL },
    { "cm/video7/hgr-an3off-fgbg", 0x2ed79ae7c027d4c3ULL },
    { "cm/video7/textcolor", 0x5505a9f6ca612d83ULL },
    { "cm/eve/dhgr-col140", 0x9adb0fbcb42d8883ULL },
    { "cm/eve/dhgr-mixed-to-140", 0x9adb0fbcb42d8883ULL },
    // 2026-12-24: HR3 without HR2 is black, not BW560 — the Eve's PLA drives
    // no colour there ([B] fuse map, roles inferred, chatmauve_plan.md
    // § 3.5.1). BW560 is HR2 + HR3 (table IX-1), under the hash HR3 had.
    { "cm/eve/dhgr-hr23-bw560", 0xaae75d8da1df975cULL },
    { "cm/eve/dhgr-hr3-blank", 0x9d77ba5943260383ULL },
    { "cm/eve/dhgr-hr13-blank", 0x9d77ba5943260383ULL },
    { "cm/eve/dhgr-hr1-col280a", 0xc936f5cd0d0c05c3ULL },
    { "cm/eve/dhgr-hr2-col280b", 0x012b65b7014c3643ULL },
    { "cm/eve/dhgr-hr12-blank", 0x9d77ba5943260383ULL },
    { "cm/eve/dhgr-hr123-cp280", 0xe969bf343d0230c3ULL },
    { "cm/eve/hgr-hrbw", 0x9cae0da6ceb78b83ULL },
    { "cm/eve/hgr-spec1", 0x54c471d499232f03ULL },
    // 2026-12-24: SPEC2 is HR1 + HR2 (Purplesoft `& GR 3`), its picture
    // unchanged; HR2 alone and the three HRDASH rows have their own, checked
    // dot by dot against the PLA's terms by chatmauve_dot_rules § 5.
    { "cm/eve/hgr-spec2", 0x133d67239b8d9f83ULL },
    { "cm/eve/hgr-hr2-only", 0x3ed6899c537ad603ULL },
    { "cm/eve/hgr-hrdash", 0x96ed58bdd3f31303ULL },
    { "cm/eve/hgr-hr13-dash", 0x96ed58bdd3f31303ULL },
    { "cm/eve/hgr-hr123-dash", 0x8a325dbce090a083ULL },
    { "cm/eve/text-txt16", 0xb9e26c8f1efc3f83ULL },
    { "cm/eve/text-txtgreen", 0x410cfa554e3ec4a6ULL },
    { "cm/eve/text80-txtgreen", 0x6b1d5c10e24e8003ULL },
    { "cm/eve/hgrmixed-txtgreen", 0xe9987dd425c80803ULL },
    // PAL beam-raced splits (DISPLAY-002, 2026-11-17).
    // 2026-11-28: the TEXT band (lines 64-127) carries no colour burst, and
    // the PAL decoder brings colour back several lines after it ends
    // (BurstMonitor.h, [A] photographs): the first HGR lines below the band
    // are grey on PAL. NTSC's killer holds colour across a 64-line band.
    // (2026-11-29: the frame stays 280 wide — only the dot stream needs 560.)
    { "pal/split-bands/ntsc", 0x6a5cfc5a5341d9f0ULL },
    { "pal/split-bands/medium", 0x61a74296071eed74ULL },
    { "pal/split-bands/4bit", 0x08f198960d08bc02ULL },
    { "pal/split-bands/chatmauve", 0x7f002a2f82df6a83ULL },
    { "pal/split-bands/monowhite", 0xd91418a5c6d4a75cULL },
    { "pal/split-bands/monogreen", 0x524fa865f8503c5cULL },
    { "pal/split-bands/monoamber", 0x5f4efe209850b7ccULL },
    { "pal/split-bands/signal", 0x31f281b24c93b7dcULL },
    // 2026-11-28: TEXT is on at every burst window of this frame (the HGR
    // part is thrown mid-line, after hpos 45), so no line carries a colour
    // burst and the PAL decoder's killer leaves luminance only: the three
    // colour LUTs now paint the HGR part from the dot stream and equal the
    // white monitor (Apple2Display_Burst.cpp; Sather IIe p. 8-16).
    { "pal/split-midline/ntsc", 0x54e93cb20cdbdd5cULL },
    { "pal/split-midline/medium", 0x54e93cb20cdbdd5cULL },
    { "pal/split-midline/4bit", 0x54e93cb20cdbdd5cULL },
    { "pal/split-midline/chatmauve", 0xe65e10f89a6e00c3ULL },
    { "pal/split-midline/monowhite", 0x7c55c3918af74383ULL },
    { "pal/split-midline/monogreen", 0x2ff03380baea7183ULL },
    { "pal/split-midline/monoamber", 0x45033b5ad470e683ULL },
    { "pal/split-midline/signal", 0x120d253fea0d143cULL },
    { "pal/split-pageflip/ntsc", 0x3d2b150591405840ULL },
    { "pal/split-pageflip/medium", 0x71f7e941bbe5fb40ULL },
    { "pal/split-pageflip/4bit", 0x6b4ccf91ae9060c0ULL },
    { "pal/split-pageflip/chatmauve", 0x44dda6362764df03ULL },
    { "pal/split-pageflip/monowhite", 0x0e18b12e6d9e7183ULL },
    { "pal/split-pageflip/monogreen", 0xef773fc0de544b03ULL },
    { "pal/split-pageflip/monoamber", 0x72d189f383d7dfc3ULL },
    { "pal/split-pageflip/signal", 0x16f380bdee990fc3ULL },
    { "pal/split-dhgr-an3/ntsc", 0x0a42e72ae2840c65ULL },
    { "pal/split-dhgr-an3/medium", 0xd366cbc5f050806aULL },
    { "pal/split-dhgr-an3/4bit", 0xd36b1f46080216c8ULL },
    { "pal/split-dhgr-an3/chatmauve", 0x46d46ab75d81cec3ULL },
    { "pal/split-dhgr-an3/monowhite", 0x54d71392674d415cULL },
    { "pal/split-dhgr-an3/monogreen", 0x28d9d1c0d9bd1d5cULL },
    { "pal/split-dhgr-an3/monoamber", 0x9feb3ea37aa6744cULL },
    { "pal/split-dhgr-an3/signal", 0x8a4a5aaf901061fcULL },
};

} // namespace

int main()
{
    const auto rawRom = checkedCharacterRom();
    if (rawRom.empty() || checkRomPixels(rawRom)) return 1;
    const bool record = std::getenv("POM2_GOLDEN_RECORD") != nullptr;
    std::string dumpName;
    int dumpLine = 0;
    if (const char* d = std::getenv("POM2_GOLDEN_DUMP")) {
        dumpName = d;
        const auto colon = dumpName.rfind(':');
        if (colon != std::string::npos) {
            dumpLine = std::atoi(dumpName.c_str() + colon + 1);
            dumpName.erase(colon);
        }
    }
    std::vector<std::pair<std::string, uint64_t>> results;

    for (const auto& sc : kScenes) {
        // pixels() per integer colour mode + the composite signal once.
        for (const auto& mo : kModes) {
            Memory mem;
            mem.setIIEMode(sc.iie);
            sc.setup(mem);

            Apple2Display disp;
            if (sc.iie) disp.setAuxMemory(mem.auxData());
            LeChatMauveCard chat;          // fresh; default COL140, colortext on
            disp.setChatMauveCard(&chat);
            disp.setHiResMode(mo.m);
            disp.render(mem);

            const size_t bytes =
                static_cast<size_t>(disp.width()) * disp.height() * sizeof(uint32_t);
            const uint64_t h = fnv1a(disp.pixels(), bytes);
            results.emplace_back(std::string(sc.name) + "/" + mo.tag, h);
        }

        // Composite signal generator (fillCompositeSignal) — integer 1-bit
        // waveform, hashed under the OE pipeline which always generates it.
        {
            Memory mem;
            mem.setIIEMode(sc.iie);
            sc.setup(mem);
            Apple2Display disp;
            if (sc.iie) disp.setAuxMemory(mem.auxData());
            LeChatMauveCard chat;
            disp.setChatMauveCard(&chat);
            disp.setHiResMode(Apple2Display::HiResMode::ColorCompositeOE);
            disp.render(mem);
            assert(disp.signalProduced() && "OE signal must be produced for every scene");
            const size_t sbytes =
                static_cast<size_t>(disp.signalWidth()) * disp.signalHeight();
            const uint64_t h = fnv1a(disp.signal(), sbytes);
            results.emplace_back(std::string(sc.name) + "/signal", h);
        }
    }

    // ── Chat Mauve per-variant decodes, hash-frozen under the ChatMauveRGB
    // pipeline only (the other pipelines ignore the card). Each entry names
    // the variant, the latch value, the Eve switch byte and the scene.
    {
        using Variant = LeChatMauveCard::Variant;
        struct CmVariant {
            const char* name;
            void      (*setup)(Memory&);
            Variant     variant;
            LeChatMauveCard::RenderMode mode;
            uint8_t     eveSwitches;   // Eve only: bit i = EveSwitch i
        };
        constexpr uint8_t HR1 = 1u << LeChatMauveCard::HR1, HR2 = 1u << LeChatMauveCard::HR2,
                          HR3 = 1u << LeChatMauveCard::HR3, TXT16 = 1u << LeChatMauveCard::TXT16,
                          TXTGREEN = 1u << LeChatMauveCard::TXTGREEN;
        const CmVariant kCmVariants[] = {
            // Féline: the three latch modes that exist on it, 160 → COL140.
            { "cm/feline/dhgr-bw560",     sDhgr,     Variant::Feline, LeChatMauveCard::RenderMode::BW560,     0 },
            { "cm/feline/dhgr-mixed",     sDhgr,     Variant::Feline, LeChatMauveCard::RenderMode::Mixed,     0 },
            { "cm/feline/dhgr-160to140",  sDhgr,     Variant::Feline, LeChatMauveCard::RenderMode::Chunky160, 0 },
            { "cm/feline/dhgr-mixed-boundary", sDhgrMixBoundary, Variant::Feline, LeChatMauveCard::RenderMode::Mixed, 0 },
            { "cm/feline/hgr-an3off-mono", sHgrAn3,  Variant::Feline, LeChatMauveCard::RenderMode::COL140,    0 },
            { "cm/feline/textcolor-plain", sTextColorCM, Variant::Feline, LeChatMauveCard::RenderMode::COL140, 0 },
            // Video-7: all four latch modes, F/B HGR when AN3 is off, F/B text.
            { "cm/video7/dhgr-mixed",     sDhgr,     Variant::Video7, LeChatMauveCard::RenderMode::Mixed,     0 },
            { "cm/video7/dhgr-chunky",    sDhgr,     Variant::Video7, LeChatMauveCard::RenderMode::Chunky160, 0 },
            { "cm/video7/hgr-an3off-fgbg", sHgrDuoAn3, Variant::Video7, LeChatMauveCard::RenderMode::COL140,  0 },
            { "cm/video7/textcolor",      sTextColorCM, Variant::Video7, LeChatMauveCard::RenderMode::COL140, 0 },
            // Eve: table IX-1 through the HR switches, TXT16 (hi = bg), TXTGREEN.
            { "cm/eve/dhgr-col140",       sDhgr,     Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    0 },
            { "cm/eve/dhgr-mixed-to-140", sDhgr,     Variant::Eve,    LeChatMauveCard::RenderMode::Mixed,     0 },
            { "cm/eve/dhgr-hr23-bw560",   sDhgr,     Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    static_cast<uint8_t>(HR2 | HR3) },
            { "cm/eve/dhgr-hr3-blank",    sDhgr,     Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    HR3 },
            { "cm/eve/dhgr-hr13-blank",   sDhgr,     Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    static_cast<uint8_t>(HR1 | HR3) },
            { "cm/eve/dhgr-hr1-col280a",  sDhgr,     Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    HR1 },
            { "cm/eve/dhgr-hr2-col280b",  sDhgr,     Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    HR2 },
            { "cm/eve/dhgr-hr12-blank",   sDhgr,     Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    static_cast<uint8_t>(HR1 | HR2) },
            { "cm/eve/dhgr-hr123-cp280",  sDhgr,     Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    static_cast<uint8_t>(HR1 | HR2 | HR3) },
            { "cm/eve/hgr-hrbw",          sHgr,      Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    static_cast<uint8_t>(HR2 | HR3) },
            { "cm/eve/hgr-spec1",         sHgr,      Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    HR1 },
            { "cm/eve/hgr-spec2",         sHgr,      Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    static_cast<uint8_t>(HR1 | HR2) },
            { "cm/eve/hgr-hr2-only",      sHgr,      Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    HR2 },
            { "cm/eve/hgr-hrdash",        sHgr,      Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    HR3 },
            { "cm/eve/hgr-hr13-dash",     sHgr,      Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    static_cast<uint8_t>(HR1 | HR3) },
            { "cm/eve/hgr-hr123-dash",    sHgr,      Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    static_cast<uint8_t>(HR1 | HR2 | HR3) },
            { "cm/eve/text-txt16",        sText40Aux, Variant::Eve,   LeChatMauveCard::RenderMode::COL140,    TXT16 },
            { "cm/eve/text-txtgreen",     sText40,   Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    TXTGREEN },
            { "cm/eve/text80-txtgreen",   sText80,   Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    TXTGREEN },
            { "cm/eve/hgrmixed-txtgreen", sHgrMixed, Variant::Eve,    LeChatMauveCard::RenderMode::COL140,    TXTGREEN },
        };
        for (const auto& v : kCmVariants) {
            Memory mem;
            mem.setIIEMode(true);
            v.setup(mem);
            Apple2Display disp;
            disp.setAuxMemory(mem.auxData());
            LeChatMauveCard chat(7, v.variant);
            chat.overrideMode(v.mode);
            for (int i = 0; i < 8; ++i)
                if ((v.eveSwitches >> i) & 1u)
                    chat.setEveSwitch(static_cast<LeChatMauveCard::EveSwitch>(i), true);
            disp.setChatMauveCard(&chat);
            disp.setHiResMode(Apple2Display::HiResMode::ChatMauveRGB);
            disp.render(mem);
            const size_t bytes =
                static_cast<size_t>(disp.width()) * disp.height() * sizeof(uint32_t);
            results.emplace_back(v.name, fnv1a(disp.pixels(), bytes));
            if (dumpName == v.name) {
                const int w = disp.width();
                const uint32_t* row = disp.pixels() + static_cast<size_t>(dumpLine) * w;
                std::printf("%s line %d (%d dots, ABGR):\n", v.name, dumpLine, w);
                for (int x = 0; x < w; ++x)
                    std::printf("%08X%s", row[x], (x % 14 == 13) ? "\n" : " ");
            }
        }
    }

    // ── PAL beam-raced splits: every integer pipeline + the signal ────────
    int splitFailures = 0;
    for (const auto& sc : kSplitScenes) {
        auto one = [&](Apple2Display::HiResMode m, bool signal, const char* tag) {
            uint64_t pal = 0, ntsc = 0;
            const std::string name = std::string(sc.name) + "/" + tag;
            if (!renderSplit(sc, VideoStandard::PAL, m, signal, &pal) ||
                !renderSplit(sc, VideoStandard::NTSC, m, signal, &ntsc)) {
                std::fprintf(stderr, "NO SPLIT: %s reached the display with no "
                             "video event\n", name.c_str());
                ++splitFailures;
                return;
            }
            // Same raster script, same visible picture: a mapping that reads
            // a PAL cycle count on a 262-line frame breaks this before it
            // breaks the pin. Except where the two MONITORS differ: the
            // colour pipelines answer a burst-less TEXT band with each
            // standard's own decoder (BurstMonitor.h), so they are pinned on
            // their PAL hash alone.
            const bool monitorDependent = m == Apple2Display::HiResMode::ColorNTSC ||
                                          m == Apple2Display::HiResMode::ColorCompMedium ||
                                          m == Apple2Display::HiResMode::ColorComp4Bit;
            if (pal != ntsc && !monitorDependent) {
                std::fprintf(stderr, "PAL/NTSC DIFFER: %s pal 0x%016llx ntsc "
                             "0x%016llx\n", name.c_str(),
                             static_cast<unsigned long long>(pal),
                             static_cast<unsigned long long>(ntsc));
                ++splitFailures;
            }
            results.emplace_back(name, pal);
        };
        for (const auto& mo : kModes) one(mo.m, false, mo.tag);
        one(Apple2Display::HiResMode::ColorCompositeOE, true, "signal");
    }
    if (splitFailures) return 1;

    if (record) {
        for (const auto& r : results)
            std::printf("    { \"%s\", 0x%016llxULL },\n",
                        r.first.c_str(),
                        static_cast<unsigned long long>(r.second));
        std::printf("// %zu golden entries\n", results.size());
        return 0;
    }

    int failures = 0;
    for (const auto& r : results) {
        auto it = kGolden.find(r.first);
        if (it == kGolden.end()) {
            std::fprintf(stderr, "MISSING golden for %s (got 0x%016llx)\n",
                         r.first.c_str(),
                         static_cast<unsigned long long>(r.second));
            ++failures;
        } else if (it->second != r.second) {
            std::fprintf(stderr,
                         "MISMATCH %s: expected 0x%016llx got 0x%016llx\n",
                         r.first.c_str(),
                         static_cast<unsigned long long>(it->second),
                         static_cast<unsigned long long>(r.second));
            ++failures;
        }
    }
    // Every pinned path must have RUN. Without this, a loop that stopped
    // producing results let the 185 pins decay to one with the test green
    // (bug hunt 2026-11-01 round 2, test quality item 6). Names are unique
    // keys on both sides, so equal sizes + no MISSING above = same set.
    std::set<std::string> produced;
    for (const auto& r : results) produced.insert(r.first);
    for (const auto& g : kGolden)
        if (!produced.count(g.first)) {
            std::fprintf(stderr, "NOT RUN: golden %s produced no frame\n",
                         g.first.c_str());
            ++failures;
        }
    if (produced.size() != results.size()) {
        std::fprintf(stderr, "display golden: %zu duplicate path name(s)\n",
                     results.size() - produced.size());
        ++failures;
    }
    if (failures) {
        std::fprintf(stderr, "display golden: %d mismatch(es)\n", failures);
        return 1;
    }
    std::printf("display golden hash: OK (%zu paths pinned)\n", results.size());
    return 0;
}
