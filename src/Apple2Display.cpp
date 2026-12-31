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

#include "Apple2Display.h"
#include "ChatMauvePalette.h"
#include "Apple2Display_Internal.h"
#include "Apple2VideoDecode.h"
#include "LeChatMauveCard.h"
#include "Memory.h"
#include "PalColourEncoder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

// NTSC artifact-decode primitives (bit doubler, artifact LUT, rotl4b, word /
// bit-stream builders, avgRgb) live in Apple2VideoDecode.h — shared by the
// HGR, DHGR and composite-signal paths. Bring them into scope so the
// per-scanline call sites below stay unqualified.
using namespace pom2::a2v;
using namespace pom2::a2disp;   // Apple2Display_Internal.h helpers

Apple2Display::Apple2Display()
    : frame(kWidth * kHeight, 0xFF000000)
    , frame80(kWidth80 * kHeight, 0xFF000000)
    , persistenceL80(kWidth80 * kHeight, 0)
    , signalBuf    (kSignalWidth * kSignalHeight, 0)
{
}

Apple2Display::ProfileModeSwitch
Apple2Display::modeForProfileSwitch(HiResMode current, bool builtinRgb,
                                    bool hasRemembered, HiResMode remembered)
{
    if (builtinRgb) {
        // Entering a profile with the adapter soldered on. Remember what the
        // user had — but only the FIRST time, or a second //c-PAL visit would
        // overwrite the memory with ChatMauveRGB and strand them there.
        if (current == HiResMode::ChatMauveRGB)
            return { HiResMode::ChatMauveRGB, hasRemembered, remembered };
        return { HiResMode::ChatMauveRGB, true, current };
    }
    // Leaving it. Restore only what WE forced; an RGB mode the user picked
    // themselves (Display menu, on a //e with the card plugged) has nothing
    // remembered against it and is left alone.
    if (current == HiResMode::ChatMauveRGB && hasRemembered)
        return { remembered, false, remembered };
    return { current, hasRemembered, remembered };
}

void Apple2Display::setHiResMode(HiResMode m)
{
    userHiResMode_.store(m, std::memory_order_relaxed);
    if (m == hiResMode) return;
    hiResMode = m;
    // Clear the phosphor history so a residual amber afterglow doesn't
    // tint a freshly-selected green or colour mode for a few frames.
    std::fill(persistenceL80.begin(), persistenceL80.end(), 0);
    phosphorAlive_ = false;
    // Clear the composite signal buffer too: if we just left the
    // OpenEmulator mode the leftover bytes would be irrelevant; if we
    // just entered it, the first frame's render() will repopulate.
    std::fill(signalBuf.begin(), signalBuf.end(), 0);
    signalProducedFlag = false;
}

void Apple2Display::setAppleWinSubMode(AppleWinSubMode m)
{
    if (m == appleWinSubMode) return;
    appleWinSubMode = m;
}

uint16_t Apple2Display::textRowAddress(int y, bool page2)
{
    // [C] II Plus BASCALC ($FBC1) gives these page-one addresses for rows 0 through 23.
    // Apple II text/lo-res row interleave: addr = base + 0x80*(y%8) +
    // 0x28*(y/8). The 8 KB DRAM dance the Apple I never had — Woz reused
    // the row counter to refresh dynamic RAM.
    const uint16_t base = page2 ? 0x0800 : 0x0400;
    return static_cast<uint16_t>(base + 0x80 * (y & 7) + 0x28 * (y >> 3));
}

uint16_t Apple2Display::hgrRowAddress(int y, bool page2)
{
    // [C] Applesoft HPOSN ($F411) returns these bases in $26/$27 on both hi-res pages.
    // HGR formula: addr = base + 0x400*(y%8) + 0x80*((y/8)%8) + 0x28*(y/64).
    // Same trick as text mode but the inner counter goes through 8 banks
    // of 8 sub-pages of 40 bytes (3 sub-pages × 64 lines = 192).
    const uint16_t base = page2 ? 0x4000 : 0x2000;
    return static_cast<uint16_t>(base
        + 0x400 * (y & 7)
        + 0x80  * ((y >> 3) & 7)
        + 0x28  * (y >> 6));
}

void Apple2Display::applyVideoEvent(Memory::DisplayState& state,
                                    Memory::VideoEventKind kind, bool value)
{
    Memory::foldVideoEvent(state, kind, value);   // one rule, shared with the beam view
}

// See the TextFrameKey comment in Apple2Display.h for why this is limited to
// full-screen text and never consulted on a beam-raced frame.
bool Apple2Display::staticTextFrameUnchanged(Memory& mem,
                                             const Memory::DisplayState& state)
{
    // MIXED counts as graphics: its bottom four text rows sit under a graphics
    // band whose painter does write phosphor persistence. Leaving the candidate
    // key invalid is all it takes to bar the next frame from skipping — render()
    // commits whatever this function leaves behind.
    if (!state.textMode || state.mixedMode) return false;

    // $0400-$0BFF covers text/lo-res pages 1 AND 2, taken from BOTH main and
    // aux. Copying the union rather than resolving which page is live keeps
    // this independent of the page/80STORE/80COL routing rules — if any byte
    // the text painters could possibly read moves, the compare fails and we
    // repaint. Over-covering costs a bigger memcmp; under-covering would show
    // a stale screen.
    constexpr size_t kBase = 0x0400, kLen = 0x0800;
    const uint8_t* mainRam = mem.data();
    const uint8_t* auxBytes = mem.videoAuxData();   // what the painters read

    TextFrameKey k;
    k.valid       = true;
    k.state       = state;
    k.iie         = mem.isIIE();
    k.flashPhase  = flashPhase_;
    k.textSharp   = oeDemod_.textSharp;
    k.mixedText   = oeDemod_.mixedText;
    k.hiResModeId = static_cast<int>(hiResMode);
    k.appleWinSub = hiResMode == HiResMode::ColorAppleWin ? static_cast<int>(appleWinSubMode) : -1;
    // The char ROM goes in by VALUE, not by pointer: reloading a different
    // character set can reuse the same heap block, so a pointer+size compare
    // could report "unchanged" across an actual glyph change and freeze the
    // old font on screen. A few KB more memcmp is not worth that risk.
    // The ACTIVE 4 KB set (an 8 KB dual-bank ROM's live half, chosen by AN2 —
    // charRomActiveData). The pointer differs between banks, so keying on it
    // makes an AN2 font switch invalidate the cached text frame.
    const uint8_t* cromData = mem.charRomBankData(state.an2);
    const std::size_t cromSize = mem.charRomActiveSize();
    k.charRom     = cromData;
    k.charRomSize = cromSize;
    // Le Chat Mauve state the guest can move without touching DisplayState and
    // without emitting a video event ($C0B0-$C0BF, see the header). currentMode
    // also rides along: it is driven by the $C05E/$C05F FIFO, which DOES emit
    // events today, but keying on it costs one int and removes the dependence
    // on that staying true.
    k.chatMauve = chatMauve;
    k.chatMauveState =
        chatMauve ? static_cast<int>(chatMauve->renderStateKey()) : -1;
    // A VidHD's text colours change with a $C022 write that moves neither
    // video RAM nor a soft switch — key on them, line by line (the card
    // follows $C022 along the beam), or the repaint is skipped.
    k.cardTextColours = cardTintSignature(mem);
    k.vram.resize(kLen * 2 + cromSize);
    std::memcpy(k.vram.data(),            mainRam + kBase, kLen);
    std::memcpy(k.vram.data() + kLen,     auxBytes + kBase, kLen);
    if (cromData && cromSize)
        std::memcpy(k.vram.data() + kLen * 2, cromData, cromSize);

    const TextFrameKey& p = textFrameKey_;
    const bool same =
        p.valid &&
        p.iie == k.iie && p.flashPhase == k.flashPhase &&
        p.textSharp == k.textSharp && p.mixedText == k.mixedText &&
        p.hiResModeId == k.hiResModeId &&
        p.charRom == k.charRom && p.charRomSize == k.charRomSize &&
        p.chatMauve == k.chatMauve && p.chatMauveState == k.chatMauveState &&
        p.cardTextColours == k.cardTextColours && p.appleWinSub == k.appleWinSub &&
        std::memcmp(&p.state, &k.state, sizeof(Memory::DisplayState)) == 0 &&
        p.vram.size() == k.vram.size() &&
        std::memcmp(p.vram.data(), k.vram.data(), k.vram.size()) == 0;

    nextTextFrameKey_ = std::move(k);
    return same;
}

void Apple2Display::renderInternal(Memory& mem,
                                   const Memory::DisplayState& state)
{
    // `state` comes from render() — the PUBLISHED frame's, never
    // `mem.getDisplayState()`. Re-reading the live one here made the full-
    // frame repaint disagree with the frame-skip key (which is built from the
    // published state): a switch thrown just after the frame boundary left
    // the key saying "nothing changed, skip" while this painted the new mode.
    renderInternalBand(mem, state, 0, kHeight);
}

void Apple2Display::renderInternalBand(Memory& mem, const Memory::DisplayState& state,
                                       int scanY0, int scanY1)
{
    if (scanY0 >= scanY1) return;
    renderInternalBandImpl(mem, state, scanY0, scanY1);
    textTintPass(mem, state, scanY0, scanY1);   // Apple2Display_ChatMauve.cpp
}

void Apple2Display::renderInternalBandImpl(Memory& mem, const Memory::DisplayState& state,
                                           int scanY0, int scanY1)
{
    const bool iie80 = mem.isIIE() && state.eightyCol;
    const int  hiResEnd = state.mixedMode ? 160 : 192;
    int gLo = 0, gHi = 0, tLo = 0, tHi = 0;

    // Single HGR / GR monochrome preserves the 14 MHz dot stream. Pair
    // averaging at 280 pixels erases delayed orange/blue and lo-res stripes.
    if (isMonochrome() && !state.textMode && !(iie80 && state.dhgr)) {
        if (bandScanlines(scanY0, scanY1, 0, hiResEnd, &gLo, &gHi))
            renderMonoGraphics(mem, state, gLo, gHi);
        if (state.mixedMode && bandRows(scanY0, scanY1, 20, 24, &tLo, &tHi)) {
            if (iie80) renderText80(mem, state, tLo, tHi, scanY0, scanY1);
            else {
                renderText(mem, state, tLo, tHi, 0, 40, scanY0, scanY1);
                upscaleFrameToFrame80(std::max(scanY0, 160), scanY1);
            }
        }
        setUseFrame80(true);
        return;
    }

    // ── Le Chat Mauve / Video-7 RGB card — single HGR (native 560 dots) ──
    // Every single-HGR state under the card comes here: AN3 on (ordinary
    // HGR), and AN3 off with 80COL off — where the Féline goes monochrome
    // ([B] Féline manual p. 38, `POKE -16290,0`), the Video-7 shows its
    // foreground/background mode ([B] at LeChatMauveCard::hgrMode; [D] MAME `hgr_update` @ e1479b7a:
    // rgb_monitor && m_dhires && !m_80col) and the Eve keeps decoding but for HR 110 and 111 ([F]
    // settled by: an Eve owner). AN3 off WITH 80COL on is DHGR: it takes
    // the IIe path below and renderDhgr asks the card again
    // (LeChatMauveCard::dhgrMode).
    // The card decides (hgrMode); this function only routes.
    const bool cm = chatMauveActive();
    const bool chatMauveHGR =
        cm && state.hiRes && !state.textMode && !(iie80 && state.dhgr);
    if (chatMauveHGR) {
        if (bandScanlines(scanY0, scanY1, 0, hiResEnd, &gLo, &gHi)) {
            const auto hm = chatMauve->hgrMode(/*an3On=*/!state.dhgr);
            if ((hm == LeChatMauveCard::HgrMode::FgBg ||
                 hm == LeChatMauveCard::HgrMode::Cp280) && auxRam != nullptr)
                renderHgrDuochrome(mem, state, gLo, gHi,
                                   chatMauve->auxHiNibbleIsForeground());
            else
                renderHiResChatMauve80(mem, state, gLo, gHi, hm);
        }
        if (state.mixedMode && !renderChatMauveMixedColourText(mem, state, scanY0, scanY1) && bandScanlines(scanY0, scanY1, 160, 192, &gLo, &gHi)) {
            if (iie80) {
                if (bandRows(scanY0, scanY1, 20, 24, &tLo, &tHi))
                    renderText80(mem, state, tLo, tHi, scanY0, scanY1);
            } else {
                if (bandRows(scanY0, scanY1, 20, 24, &tLo, &tHi))
                    renderText(mem, state, tLo, tHi, 0, 40, scanY0, scanY1);
                upscaleFrameToFrame80(gLo, gHi);
            }
        }
        setUseFrame80(true);
        return;
    }

    // ── Le Chat Mauve / Video-7 RGB card — colour TEXT ───────────────────
    // Video-7 F/B (AN3 OFF, 80COL off, hi nibble = fg — [B] at LeChatMauveCard::textMode; [D] MAME
    // `text_update` @ e1479b7a, m_dhires) and the Eve's TXT16 ([B] Eve
    // manual IV-2.2: $C0B9, 80COL off, hi nibble = bg). Plain and Green
    // fall through to the motherboard's text painters (Green is tinted
    // afterwards).
    if (cm && mem.isIIE() && state.textMode && auxRam != nullptr &&
        chatMauve->textMode(state.eightyCol, /*an3On=*/!state.dhgr)
            == LeChatMauveCard::TextMode::Color) {
        if (bandRows(scanY0, scanY1, 0, 24, &tLo, &tHi))
            renderTextChatMauveFgBg(mem, state, tLo, tHi, scanY0, scanY1,
                                    chatMauve->auxHiNibbleIsForeground());
        setUseFrame80(true);
        return;
    }

    // ── IIe 80-column native paths (560-wide frame80) ───────────────────
    if (iie80) {
        if (state.textMode) {
            if (bandRows(scanY0, scanY1, 0, 24, &tLo, &tHi))
                renderText80(mem, state, tLo, tHi, scanY0, scanY1);
            setUseFrame80(true);
            return;
        }
        if (state.hiRes && state.dhgr) {
            if (bandScanlines(scanY0, scanY1, 0, hiResEnd, &gLo, &gHi))
                renderDhgr(mem, state, gLo, gHi);
            if (state.mixedMode && bandRows(scanY0, scanY1, 20, 24, &tLo, &tHi))
                renderText80(mem, state, tLo, tHi, scanY0, scanY1);
            setUseFrame80(true);
            return;
        }
        if (!state.hiRes && state.dhgr) {
            const int blockEnd = state.mixedMode ? 40 : 48;
            if (bandScanlines(scanY0, scanY1, 0, blockEnd * 4, &gLo, &gHi))
                renderLoResDouble(mem, state, gLo / 4, (gHi + 3) / 4, gLo, gHi);
            if (state.mixedMode && bandRows(scanY0, scanY1, 20, 24, &tLo, &tHi))
                renderText80(mem, state, tLo, tHi, scanY0, scanY1);
            setUseFrame80(true);
            return;
        }
        if (state.mixedMode) {
            if (state.hiRes && bandScanlines(scanY0, scanY1, 0, 160, &gLo, &gHi))
                renderHiRes(mem, state, gLo, gHi);
            else if (!state.hiRes && bandScanlines(scanY0, scanY1, 0, 160, &gLo, &gHi))
                renderLoRes(mem, state, gLo / 4, (gHi + 3) / 4, 0, 40, gLo, gHi);
            if (gLo < gHi)
                upscaleFrameToFrame80(gLo, gHi);
            if (bandRows(scanY0, scanY1, 20, 24, &tLo, &tHi))
                renderText80(mem, state, tLo, tHi, scanY0, scanY1);
            setUseFrame80(true);
            return;
        }
    }

    if (cm && renderChatMauveGrMixed(mem, state, scanY0, scanY1)) return;   // _ChatMauve.cpp
    // ── Legacy 280-wide path (frame) ────────────────────────────────────
    setUseFrame80(false);
    if (state.textMode) {
        if (bandRows(scanY0, scanY1, 0, 24, &tLo, &tHi))
            renderText(mem, state, tLo, tHi, 0, 40, scanY0, scanY1);
    } else if (state.hiRes) {
        if (bandScanlines(scanY0, scanY1, 0, 192, &gLo, &gHi))
            renderHiRes(mem, state, gLo, gHi);
        if (state.mixedMode && bandRows(scanY0, scanY1, 20, 24, &tLo, &tHi))
            renderText(mem, state, tLo, tHi, 0, 40, scanY0, scanY1);
    } else {
        if (bandScanlines(scanY0, scanY1, 0, 48 * 4, &gLo, &gHi))
            renderLoRes(mem, state, gLo / 4, (gHi + 3) / 4, 0, 40, gLo, gHi);
        if (state.mixedMode && bandRows(scanY0, scanY1, 20, 24, &tLo, &tHi))
            renderText(mem, state, tLo, tHi, 0, 40, scanY0, scanY1);
    }

    // Beam-raced replay under the Chat Mauve (bandLatch_ >= 0 only inside
    // renderBeamRacing's paint): bridge this 280-wide band into frame80 so
    // it shares a buffer with the card's 560-wide segments — DIX rasters
    // mix TEXT/GR bands with Féline HGR inside one frame. Static frames
    // keep the native 280 render (goldens untouched).
    if ((cm && bandLatch_ >= 0) || force560_) {
        upscaleFrameToFrame80(scanY0, scanY1);
        setUseFrame80(true);
    }
}

Apple2Display::RasterPos Apple2Display::frameCycleToPos(uint64_t emuCycle,
                                                       VideoStandard std)
{
    // Mirror Memory::pushVideoEventLocked's scanline derivation so this maps
    // a VideoEvent's emuCycle back to the exact (scanline, byteCol) the
    // recorder stamped — only the horizontal component was discarded before.
    // PAL = 312 lines/frame, NTSC = 262; the 65-cycle line is the same.
    const VideoTiming& t = pom2VideoTiming(std);
    const uint64_t kCyclesPerScanline = static_cast<uint64_t>(t.cyclesPerScanline);
    const uint64_t kScanlinesPerFrame = static_cast<uint64_t>(t.scanlinesPerFrame);
    const uint64_t rawLine = (emuCycle / kCyclesPerScanline) % kScanlinesPerFrame;
    // VBL lines collapse to kHeight (192) — the SAME "frame end, not
    // visible" stamp Memory::pushVideoEventLocked records, so this really
    // is the recorder's inverse. (It briefly clamped to 191 instead; any
    // consumer re-deriving an event's line from emuCycle would have
    // resurrected the spurious line-191 split the 192 stamp eliminated.)
    // The visible replay consumes only byteCol from this function.
    const int scanline = rawLine < static_cast<uint64_t>(kHeight)
                             ? static_cast<int>(rawLine)
                             : kHeight;
    // The 40-byte visible window opens at horizontal cycle 25 (the first 25
    // cycles of each scanline are horizontal blanking). A switch thrown in
    // HBL (hpos < 25) lands at byteCol 0 → it governs the whole upcoming line;
    // a switch inside the window splits the line at that byte boundary. The
    // exact transition cycle within a character clock is a later refinement;
    // v1 is "visually correct at the column boundary".
    const int hpos    = static_cast<int>(emuCycle % kCyclesPerScanline);
    // -24, not -25. The visible window does open at hpos 25, but a soft
    // switch performed AT hpos 25+c is too late to affect column c: the
    // video scanner latches that byte during phi1 of the cycle whose phi2
    // the CPU is using for its access, so the switch first shows at column
    // c+1. Hence the effective mapping is one cycle earlier than the raw
    // window offset.
    //
    // [A] French Touch's MAD EFFECT, code tuned on the iron (ruling of
    // 2026-11-08, CLAUDE.md) — read by REPLAY in POM2, not by a capture on
    // hardware: replaying it (GPLv3
    // sources in disks_5.4/demo/madef/) and sweeping all 65 candidate
    // phases, the demo's 192 per-scanline lit-run starts ($C055 — their
    // column IS the silhouette it draws) land wholly inside the 40-column
    // window only for offsets **21..24**, and nowhere else. 25 sat just
    // outside that band, which is exactly why the leftmost scanlines of the
    // picture spilled one cycle into HBL and clamped to column 0 while the
    // rest drew correctly. 24 is the edge of the measured band and the one
    // value with a mechanism behind it.
    //
    // (Sweeping ALL switches instead has no solution: the `$C054` that
    // CLOSES the lit run is legitimately thrown in HBL — a switch in
    // blanking governs the whole upcoming line. Only the opening switch
    // must be inside the window.)
    const int byteCol = std::clamp(hpos - kVideoAccessColumnOffset, 0, 40);
    return {scanline, byteCol};
}

void Apple2Display::patchMixedTextBand(Memory& mem,
                                       const Memory::DisplayState& state,
                                       const std::vector<Memory::VideoEvent>& events)
{
    // `state` is the PUBLISHED frame's state, handed down by render() — the
    // same one that chose this path. Polling `mem.getDisplayState()` here
    // instead asked the LIVE recording frame, which the CPU worker has
    // already advanced past: a guest that flipped to TEXT after the frame
    // closed skipped the band entirely (the demod's graphics rows stayed
    // under the text), and a page flip drew it from the wrong page.
    // A switch thrown INSIDE the band beam-races the band. The graphics rows
    // above it were already replayed per segment into the composite signal;
    // the band used to be painted once from the end-of-frame state, so a
    // DIX-style per-line page split inside rows 160-191 drew both halves
    // from one page — and only under the three composite pipelines, the
    // LUT/RGBA ones got it right, so the picture changed with the display
    // mode. Paint the band per segment, in the 560 domain frame80 lives in.
    //
    // This test comes FIRST, and the frame's end state is only consulted
    // when there is no split: a frame that leaves mixed mode inside the
    // band ends non-mixed, and returning on that left the rows the signal
    // builder blanked (see `mixedBandLeftBlack_`) with nobody to paint them.
    bool bandSplit = false;
    for (const auto& e : events)
        if (e.scanline >= kMixedTextFirstScanline && e.scanline < kHeight) {
            bandSplit = true;
            break;
        }
    if (!bandSplit && (!state.mixedMode || state.textMode)) return;
    if (bandSplit) {
        Memory::DisplayState beamStart = mem.getDisplayStateAtFrameStart();
        applyIdleSwitchOverride(beamStart, mem);
        force560_ = true;
        forEachBeamSegment(beamStart, events, mem.videoStandard(), 0b11,
            [&](const Memory::DisplayState& st, int y0, int y1, int col0, int col1,
                uint8_t) {
                if (y1 <= kMixedTextFirstScanline) return;
                renderInternalSegment(mem, st, std::max(y0, kMixedTextFirstScanline),
                                      y1, col0, col1);
            }, bandHook());
        force560_ = false;
        setUseFrame80(true);
        return;
    }

    // The band's PAGE comes from the rule that chose the graphics rows' page
    // above it (forEachBeamSegment's one-way page flip, Apple2Display_Beam.cpp):
    // with no beam-time RAM, a frame whose PAGE2 throws all go one way shows
    // the final page on the whole picture — and that rule counts a throw made
    // in vertical blanking, which render()'s `state` leaves out. Painted from
    // `state`, the band came from the OTHER text page than the graphics rows
    // of the same picture and than the LUT and mono pipelines' band, for the
    // one frame the write log does not cover (the first with events after a
    // quiet stretch, the one after a rewind or a snapshot load). Found by a
    // differential fuzz of the pipelines, 2026-12-05 (DISPLAY-016).
    Memory::DisplayState band = state;
    if (!bandHook()) {
        bool pageOn = false, pageOff = false;
        for (const auto& e : events)
            if (e.kind == Memory::VideoEventKind::Page2)
                (e.value ? pageOn : pageOff) = true;
        if (pageOn != pageOff) band.page2 = pageOn;
    }
    if (patchMixedTextByCuts(mem, band)) return;   // Apple2Display_Beam.cpp
    if (mem.isIIE() && band.eightyCol)
        renderText80(mem, band, 20, 24);
    else {
        renderText(mem, band, 20, 24);
        upscaleFrameToFrame80(kMixedTextFirstScanline, kHeight);
    }
    setUseFrame80(true);   // the rows just painted, as renderInternalBand's tints them
    textTintPass(mem, band, kMixedTextFirstScanline, kHeight);
}

void Apple2Display::render(Memory& mem)
{
    // A card that froze its picture (a VidHD's $C06E pause) keeps the monitor
    // on its last frame: nothing is repainted, nothing republished. The first
    // frame of an epoch is always painted: a session saved paused, or a rewind
    // into a pause, would otherwise keep the previous machine's picture.
    const std::array<uint64_t, 2> epochs{cardVideo_ ? cardVideo_->pictureEpoch() : 0,
                                         cardVideoAlt_ ? cardVideoAlt_->pictureEpoch() : 0};
    const bool sameSource = paintedCardSource_ == cardVideo_ && paintedCardEpochs_ == epochs;
    paintedCardSource_ = cardVideo_;
    paintedCardEpochs_ = epochs;
    if (cardVideo_ && sameSource && cardMonitor_ != CardMonitor::Apple &&
        (cardVideo_->holdsPicture() || (cardVideoAlt_ && cardVideoAlt_->holdsPicture()))) return;
    // The static-text skip key is published when render() returns, on every
    // path — see commitTextFrameKey() and the two-slot rationale in the header.
    // Doing it here rather than at the bottom of the function means the frame
    // this render() paints is the one the key describes even if a future edit
    // grows an early return.
    struct KeyPublisher {
        Apple2Display* self;
        ~KeyPublisher() { self->commitTextFrameKey(); }
    } keyPublisher{this};
    cardBorder_.store(!isMonochrome() ? cardBorderNow() : 0,
                      std::memory_order_relaxed);
    // The video scanner reads RamWorks bank 0 whatever bank the CPU selected
    // (Memory::videoAuxData). The pointer moves with the bank, so it is
    // re-derived here, once per frame, and only for this Memory's own aux —
    // a caller that handed us a scratch buffer keeps it.
    auxRam = (auxRamSource_ && auxRamSource_ == mem.auxData())
           ? mem.videoAuxData() : auxRamSource_;
    // A demod armed for the PREVIOUS frame's signal must not fire onto the
    // pixels this frame is about to paint; whoever wants it has already had
    // its chance (pixels() / finishPendingCpuDemod() run it lazily), and the
    // paths below re-arm it for this frame when the mode still calls for one.
    pendingCpuDemodRows_ = 0;
    pendingBurstPaint_   = false;

    // The frame counter is the idle gate's and the burst model's frame index,
    // and its delta paces phosphor persistence. Derive it from the EMULATED frame index
    // (cycleCounter / cycles-per-video-frame, standard-aware) instead of
    // ++ per render call: the UI renders at the HOST monitor's refresh
    // (vsync — 120/144 Hz panels exist), which made FLASH blink 2-2.4×
    // too fast there, and PAL machines flashed at the NTSC rate. MAME's
    // flash is frame_number() & 0x10 at the machine's own 50/60 Hz;
    // frameCounter = emulated frame index reproduces exactly that.
    {
        const auto& vt = pom2VideoTiming(mem.videoStandard());
        const uint64_t emuFrame = mem.videoNow() /
            (65ull * static_cast<uint64_t>(vt.scanlinesPerFrame));
        // Reads lastRenderCycle_, so it runs before that is updated below.
        decayPhosphor(emuFrame, mem.getCycleCounter());
        frameCounter  = static_cast<uint32_t>(emuFrame);
        // The //e's flash is the frame count (`frame_number() & 0x10`); the
        // ][ and ][+ have a 555 astable for it instead, 2.18 Hz whatever the
        // video standard (textFlashPhase, with the sources; [D] MAME
        // apple2video.cpp:1166-1176 @ mame0289 rounds it to 2 Hz).
        // One rule, shared with whoever must blink in step with this
        // screen (textFlashPhase); a scratch display that is never clocked
        // takes the live machine's phase instead (setFlashPhaseOverride).
        flashPhase_ = flashOverride_ >= 0 ? flashOverride_ != 0 : textFlashPhase(mem);
    }
    // A PAL //e's colours come out of its own encoder (PalColourEncoder.h);
    // a scratch display takes the live machine's answer (setPalEncoderOverride).
    {
        const bool palEnc = palEncOverride_ >= 0 ? palEncOverride_ != 0 : palEncoderFor(mem);
        if (palEnc != palEncoder_) {
            palEncoder_ = palEnc;
            palEncoderActive_.store(palEnc);
            framebufferMutated();
        }
    }
    const bool cycleMoved = mem.getCycleCounter() != lastRenderCycle_;
    // Is the machine actually running? (see the cpuIdle_ member comment)
    {
        const uint64_t cyc = mem.getCycleCounter();
        // Two ways to be idle. The cycle counter standing still is the plain
        // one (paused, breakpoint). The second keeps the override alive
        // across a Step: a handful of cycles moves the counter but publishes
        // no new video frame, so `state` below is still the same frozen
        // published frame — dropping the override there reverted a poked
        // mode for ~17 000 cycles. `frameCounter` is the publication index
        // (it moves exactly when advanceCycles closes a video frame), and
        // the `cpuIdle_` term keeps a running machine on a fast host monitor
        // — two renders inside one published frame — out of this branch.
        // The `cyc - lastRenderCycle_ <= 8` clamp is what makes the second
        // clause mean "a Step" and not "a resume": on the first render after
        // the machine starts running again the counter has moved by thousands
        // of cycles while the publication index has not yet ticked, so the
        // clause held and applyIdleSwitchOverride folded every live switch
        // onto the still-frozen published frame for one or two UI frames. A
        // backwards jump (rewind) wraps the unsigned subtraction huge, which
        // also drops the override — the right answer there too.
        const bool wasIdle = cpuIdle_;
        cpuIdle_ = renderedOnce_ && !machineRunning_ &&
                   (cyc == lastRenderCycle_ ||
                    (wasIdle && frameCounter == lastRenderFrame_ &&
                     cyc - lastRenderCycle_ <= 8));
        lastRenderCycle_ = cyc;
        lastRenderFrame_ = frameCounter;
        renderedOnce_ = true;
        if (!cpuIdle_) liveStateAtRun_ = mem.getDisplayState();
    }
    mixedCompositeUsesFb_ = false;

    // Routing state must describe the PUBLISHED frame — the one whose
    // pixels we are about to paint — not the live recording frame that is
    // already running ahead of it. `mem.getDisplayState()` is the live
    // one: with beam-raced content, a mid-frame switch that happened
    // AFTER the published frame closed (say the guest flipping back to
    // TEXT) chose the wrong demod/mixed path for pixels that were still
    // graphics, and `lastRenderState_` — documented as "the published
    // frame's snapshot" and used by the present path — carried the same
    // error. Fold the published events onto the published frame-start
    // state instead; with no events the two are identical, so the
    // non-beam-raced path is unchanged.
    //
    // A frame with NO events used to fall through to the live state, which
    // is the same error one frame later: nothing happened DURING the
    // published frame, but the guest may well have thrown a switch right
    // after it closed (that switch sits in Memory's recording log, not in
    // `events`), and painting the published frame in the new mode flipped it
    // a frame early. `frameCounter > 0` is the machine having completed a
    // video frame, i.e. Memory having published one: before that the
    // published snapshot is still the power-on default and the live state is
    // the only description of the screen there is — which is also how the
    // display tests drive this class, poking soft switches into Memory with
    // no clock running at all.
    auto events = mem.takeVideoEvents();
    updateIdleVideoRam(mem, cycleMoved);
    Memory::DisplayState state = mem.getDisplayState();
    //
    // Last: a STOPPED machine publishes nothing at all (no cycles, no frame
    // boundaries), so the snapshot above is frozen while the debugger / the
    // AI server / the paint editor poke $C051 or $C00D. Fold those pokes in —
    // see applyIdleSwitchOverride.
    if (!events.empty() || frameCounter > 0) {
        state = mem.getDisplayStateAtFrameStart();
        // Events stamped at scanline kHeight happened in VBL: the beam had
        // already finished the picture, and BOTH replays (renderBeamRacing,
        // fillCompositeSignal) skip them for exactly that reason. Folding
        // them in here described the NEXT frame instead of this one — a
        // guest that clears MIXED during VBL (the tear-free idiom) left the
        // composite pipelines with a text band nobody painted.
        for (const auto& e : events)
            if (e.scanline < kHeight) applyVideoEvent(state, e.kind, e.value);
        applyIdleSwitchOverride(state, mem);
    }
    lastRenderState_ = state;   // published-frame snapshot for present-path decisions

    // TEXT + AN0 under a Videx Videoterm, SHR under a VidHD: the card's
    // picture replaces this frame entirely (renderCardPicture, Apple2Display.h).
    if (renderCardPicture(mem, state)) {
        burstReport_.kind = pom2::BurstReportKind::CardPicture;   // burstReport(): no Apple burst shown
        return publishCardBorderRows(mem, /*cardPicture=*/true);
    }
    publishCardBorderRows(mem, /*cardPicture=*/false);
    CardModeScope cardModes(*this, mem, events);   // a card's rules for the Apple's modes
    BeamTimeRam beamRam(*this, mem, events);   // after the card: see _Beam.cpp
    noteHblFetch(mem, events); noteDoubleResRows(mem, events);   // hblDot, the 7-dot lead (_Beam.cpp)
    computeBurstResponse(mem, events);         // per-line colour burst (_Burst.cpp)
    // Whether the 32-row text band needs patching is NOT a property of the
    // frame's final state, and it is not "any band was mixed graphics"
    // either. It is exactly: did fillCompositeSignal leave scanlines
    // [160,192) black for some band? It leaves them black for every band
    // that is mixed GRAPHICS and reaches into them (crisp mono text is
    // composited after demod), and paints them for every band that does
    // not. So the signal builder records the answer itself, in
    // `mixedBandLeftBlack_`, and the three patch gates below read it.
    //
    // Gating on the FINAL state instead lost the band whenever the guest
    // left mixed mode INSIDE it — `$C052` at scanline 170 on a French
    // Touch-style raster split: the LUT/mono pipelines painted text rows 20
    // and 21 (scanlines 160-169) and the three composite pipelines showed
    // 10 black scanlines, because the patch that fills them never ran.
    // Gating on "any band was mixed graphics" is the opposite error (it
    // repaints a band that was fully demodulated); this is neither.

    // Both ColorCompositeOE and ColorAppleWin consume the same 14.318 MHz
    // composite bitstream. ColorCompositeOE hands it to MainWindow's GLSL
    // demod pass (signalProduced() = true is the gate) AND keeps a framebuffer
    // (the NTSC-LUT render, below) as the fallback shown when the shader is
    // unavailable. The CPU demods overwrite the entire 560-wide frame80, so
    // the painters' framebuffer would be discarded: they are skipped (falls
    // through to renderInternal only if the signal can't be produced).
    // Full-screen TEXT is the painters' crisp mono — same as MAME/LUT and the
    // GPU textSharp bypass — except: OE-CPU mirrors the GPU's textSharp toggle
    // exactly (unchecked, the GPU shader demodulates full-screen TEXT, so the
    // CPU twin must too); AppleWin's TV decodes it through its
    // black-and-white table (soft), over the painters' frame, which the
    // static-text skip keeps when nothing moved. AppleWin decodes every frame
    // that shows any graphics, whatever its last switch (a frame that ENDED
    // in TEXT fell to the MAME table until 2026-12-05).
    const bool appleWin   = (hiResMode == HiResMode::ColorAppleWin);
    const bool oeCpu      = (hiResMode == HiResMode::ColorCompositeOECpu);
    const bool oeDemodsText = oeCpu && !oeDemod_.textSharp;
    bool awGfx = false;
    if (appleWin) {
        Memory::DisplayState s0 = (!events.empty() || frameCounter > 0)
                                      ? mem.getDisplayStateAtFrameStart() : mem.getDisplayState();
        applyIdleSwitchOverride(s0, mem);
        awGfx = !s0.textMode || !state.textMode;
        for (const auto& e : events)
            awGfx = awGfx || (e.kind == Memory::VideoEventKind::TextMode && !e.value && e.scanline < kHeight);
    }
    const bool awSoftText = appleWin && !awGfx && appleWinSubMode == AppleWinSubMode::Tv &&
                            !frameHasCardTextTint(mem);
    const bool cpuDemodGfx  = (oeCpu && (!state.textMode || oeDemodsText)) || awGfx;
    const bool needSignal = (hiResMode == HiResMode::ColorCompositeOE) || oeCpu || appleWin;

    // The published frame's soft-switch log, fetched ONCE above (a copy, so
    // re-rendering one frame at 60 Hz over 50 Hz PAL is safe), feeds BOTH the
    // RGBA beam-racing path and the composite signal builder below — so
    // mid-scanline switches reach the OE/AppleWin pictures, not just LUT.
    bool repainted = !cpuDemodGfx;
    if (!cpuDemodGfx) {
        if (events.empty()) {
            // Repaint unless this is the very same full-screen text frame that
            // is already in the framebuffer. Beam-raced frames take the else
            // branch and are never skipped.
            repainted = !beamCuts_.empty() || !staticTextFrameUnchanged(mem, state);
            if (repainted) renderInternalBeamTime(mem, state);   // = renderInternal, banded
        } else {
            // A beam-raced frame publishes no key: the framebuffer no longer
            // corresponds to any single whole-frame text state.
            renderBeamRacing(mem, events);
        }
    }
    // A CPU demod about to overwrite frame80 publishes no key either.

    // fillCompositeSignal sets this; with no signal there are no black rows.
    mixedBandLeftBlack_ = false;
    signalProducedFlag = needSignal ? fillCompositeSignal(mem, events) : false;

    if (cpuDemodGfx && !signalProducedFlag) {
        // Defensive fallback: no signal → render the normal framebuffer so
        // the screen isn't left showing the previous frame's demod output.
        renderInternal(mem, state);
    }

    // The 17-tap FP demod (~1-2 ms) is DEFERRED to finishPendingCpuDemod():
    // it consumes only signalBuf (filled above) and writes frame80 — both
    // display-owned, shared with the AI server's /screen under demodMutex — so it doesn't need the caller's
    // stateMutex, which used to stall the CPU worker every UI frame. The
    // mixed text band is patched HERE (it reads guest RAM → needs the
    // lock); the deferred demod is per-row and only rewrites the graphics
    // rows [0, 160) in mixed mode, so the patch survives it.
    if (oeCpu && signalProducedFlag && (!state.textMode || oeDemodsText)) {
        if (mixedBandLeftBlack_) {
            patchMixedTextBand(mem, state, events);
            scheduleCpuDemodInto80(kMixedTextFirstScanline);
        } else {
            scheduleCpuDemodInto80(kSignalHeight);
        }
    }

    // Same gate as the CPU twin above: a frame that ENDS in TEXT with Sharp
    // text on is shown from the painters' framebuffer in both, band or not
    // (the GPU mode demodulated it and its twin did not: 17 frames in 3 000
    // of a fuzz differed, bug hunt 2026-12-05). Spelled with textSharp, not
    // oeDemodsText — that one is the CPU mode's and always false here, which
    // left the band black on a frame ending in TEXT with Sharp text OFF.
    if ((mixedBandLeftBlack_ && hiResMode == HiResMode::ColorCompositeOE)
        && signalProducedFlag && (!state.textMode || !oeDemod_.textSharp)) {
        patchMixedTextBand(mem, state, events);
        scheduleCpuDemodInto80(kMixedTextFirstScanline);
        mixedCompositeUsesFb_ = true;
    }
    // The shader has one phase uniform: a frame whose bands differ is
    // demodulated on the CPU, row by row, like the mixed band above.
    if (hiResMode == HiResMode::ColorCompositeOE && signalProducedFlag &&
        !signalPhaseUniform_ && !mixedCompositeUsesFb_ &&
        !(state.textMode && oeDemod_.textSharp)) {
        scheduleCpuDemodInto80(kSignalHeight);
        mixedCompositeUsesFb_ = true;
    }

    if (appleWin && signalProducedFlag && (awGfx || (awSoftText && repainted)))
        renderAppleWinFrame(mem, events, state, !awGfx);   // Apple2Display_Burst.cpp
    finishBurstFrame(mem, events, state);   // the per-line burst (_Burst.cpp)
}

void Apple2Display::finishPendingCpuDemod()
{
    if (pendingCpuDemodRows_ <= 0 && !pendingBurstPaint_) return;
    if (pendingCpuDemodRows_ > 0) {
        renderCompositeOeCpu(pendingCpuDemodRows_);
        pendingCpuDemodRows_ = 0;
    }
    // The burst's per-pixel work on the painters' rows (Apple2Display_Burst.cpp):
    // after the demod, which writes the rows above them.
    paintPendingBurst();
    // This runs after render() returned (pixels(), or MainWindow once it has
    // dropped stateMutex) and rewrites frame80 — the closing half of the
    // contract scheduleCpuDemodInto80() opened. The frames that arm it never
    // publish a key, so this is normally a no-op; stating it here keeps the
    // rule "the code that writes the framebuffer is the code that invalidates"
    // true of the deferred write as well as of the scheduling.
    framebufferMutated();
}

void Apple2Display::demodCompositeForCapture()
{
    if (hiResMode != HiResMode::ColorCompositeOE) return;
    if (!signalProducedFlag) return;
    // Frames where the GPU path itself presents the framebuffer already
    // have correct pixels(): mixed graphics+text (CPU demod band + patched
    // text rows, pendingCpuDemodRows_ set by render()) and sharp TEXT.
    if (mixedCompositeUsesFb_) return;
    if (lastRenderState_.textMode && oeDemod_.textSharp) return;
    // From here the capture owns the framebuffer: frame80 is about to hold a
    // demodulated image the on-screen (GPU-demodulated) frame never had, and
    // width() jumps to 560. scheduleCpuDemodInto80 drops the static-text key
    // with it, so the next render() rebuilds the display's own image instead
    // of skipping and leaving the capture's pixels up — a /screen taken on a
    // motionless TEXT screen used to soften it until the guest touched a byte.
    scheduleCpuDemodInto80(kSignalHeight);
}

// ─── Text mode ────────────────────────────────────────────────────────────

// Built-in 5×7 monospaced ASCII font, packed as 8 bytes per glyph (top→bottom).
// Bits 0-4 = pixel pattern, MSB-left: bit 4 is the leftmost dot, bit 0 the
// rightmost (glyphRows7's fallback reads `(row8 >> (5 - gx)) & 1`, and the
// glyph data is authored that way — e.g. '/' has 0x01 on its TOP row, the
// top-right dot). Only the printable
// range ($20-$7F) is fleshed out — control codes render as a checker pattern.
// Characters not commonly used by Apple II text output (lowercase) inherit
// from their uppercase counterparts; original Apple II only had uppercase
// anyway so this matches the visual.
static const uint8_t kAscii5x7[96 * 8] = {
    // 0x20 ' '
    0,0,0,0,0,0,0,0,
    // 0x21 '!'
    0x04,0x04,0x04,0x04,0x04,0x00,0x04,0x00,
    // 0x22 '"'
    0x0A,0x0A,0x0A,0,0,0,0,0,
    // 0x23 '#'
    0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A,0,
    // 0x24 '$'
    0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04,0,
    // 0x25 '%'
    0x19,0x19,0x02,0x04,0x08,0x13,0x13,0,
    // 0x26 '&'
    0x08,0x14,0x14,0x08,0x15,0x12,0x0D,0,
    // 0x27 '\''
    0x04,0x04,0x08,0,0,0,0,0,
    // 0x28 '('
    0x02,0x04,0x08,0x08,0x08,0x04,0x02,0,
    // 0x29 ')'
    0x08,0x04,0x02,0x02,0x02,0x04,0x08,0,
    // 0x2A '*'
    0x00,0x04,0x15,0x0E,0x15,0x04,0x00,0,
    // 0x2B '+'
    0x00,0x04,0x04,0x1F,0x04,0x04,0x00,0,
    // 0x2C ','
    0,0,0,0,0,0x04,0x04,0x08,
    // 0x2D '-'
    0x00,0x00,0x00,0x1F,0x00,0x00,0x00,0,
    // 0x2E '.'
    0,0,0,0,0,0x0C,0x0C,0,
    // 0x2F '/'
    0x01,0x01,0x02,0x04,0x08,0x10,0x10,0,
    // 0x30 '0'
    0x0E,0x11,0x13,0x15,0x19,0x11,0x0E,0,
    // 0x31 '1'
    0x04,0x0C,0x04,0x04,0x04,0x04,0x0E,0,
    // 0x32 '2'
    0x0E,0x11,0x01,0x02,0x04,0x08,0x1F,0,
    // 0x33 '3'
    0x0E,0x11,0x01,0x06,0x01,0x11,0x0E,0,
    // 0x34 '4'
    0x02,0x06,0x0A,0x12,0x1F,0x02,0x02,0,
    // 0x35 '5'
    0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E,0,
    // 0x36 '6'
    0x06,0x08,0x10,0x1E,0x11,0x11,0x0E,0,
    // 0x37 '7'
    0x1F,0x01,0x02,0x04,0x08,0x08,0x08,0,
    // 0x38 '8'
    0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E,0,
    // 0x39 '9'
    0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C,0,
    // 0x3A ':'
    0,0,0x0C,0x0C,0,0x0C,0x0C,0,
    // 0x3B ';'
    0,0,0x0C,0x0C,0,0x0C,0x04,0x08,
    // 0x3C '<'
    0x02,0x04,0x08,0x10,0x08,0x04,0x02,0,
    // 0x3D '='
    0,0,0x1F,0,0x1F,0,0,0,
    // 0x3E '>'
    0x08,0x04,0x02,0x01,0x02,0x04,0x08,0,
    // 0x3F '?'
    0x0E,0x11,0x01,0x02,0x04,0x00,0x04,0,
    // 0x40 '@'
    0x0E,0x11,0x01,0x0D,0x15,0x15,0x0E,0,
    // 0x41 'A'
    0x0E,0x11,0x11,0x11,0x1F,0x11,0x11,0,
    // 0x42 'B'
    0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E,0,
    // 0x43 'C'
    0x0E,0x11,0x10,0x10,0x10,0x11,0x0E,0,
    // 0x44 'D'
    0x1C,0x12,0x11,0x11,0x11,0x12,0x1C,0,
    // 0x45 'E'
    0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F,0,
    // 0x46 'F'
    0x1F,0x10,0x10,0x1E,0x10,0x10,0x10,0,
    // 0x47 'G'
    0x0E,0x11,0x10,0x17,0x11,0x11,0x0F,0,
    // 0x48 'H'
    0x11,0x11,0x11,0x1F,0x11,0x11,0x11,0,
    // 0x49 'I'
    0x0E,0x04,0x04,0x04,0x04,0x04,0x0E,0,
    // 0x4A 'J'
    0x07,0x02,0x02,0x02,0x02,0x12,0x0C,0,
    // 0x4B 'K'
    0x11,0x12,0x14,0x18,0x14,0x12,0x11,0,
    // 0x4C 'L'
    0x10,0x10,0x10,0x10,0x10,0x10,0x1F,0,
    // 0x4D 'M'
    0x11,0x1B,0x15,0x15,0x11,0x11,0x11,0,
    // 0x4E 'N'
    0x11,0x11,0x19,0x15,0x13,0x11,0x11,0,
    // 0x4F 'O'
    0x0E,0x11,0x11,0x11,0x11,0x11,0x0E,0,
    // 0x50 'P'
    0x1E,0x11,0x11,0x1E,0x10,0x10,0x10,0,
    // 0x51 'Q'
    0x0E,0x11,0x11,0x11,0x15,0x12,0x0D,0,
    // 0x52 'R'
    0x1E,0x11,0x11,0x1E,0x14,0x12,0x11,0,
    // 0x53 'S'
    0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E,0,
    // 0x54 'T'
    0x1F,0x04,0x04,0x04,0x04,0x04,0x04,0,
    // 0x55 'U'
    0x11,0x11,0x11,0x11,0x11,0x11,0x0E,0,
    // 0x56 'V'
    0x11,0x11,0x11,0x11,0x11,0x0A,0x04,0,
    // 0x57 'W'
    0x11,0x11,0x11,0x15,0x15,0x15,0x0A,0,
    // 0x58 'X'
    0x11,0x11,0x0A,0x04,0x0A,0x11,0x11,0,
    // 0x59 'Y'
    0x11,0x11,0x11,0x0A,0x04,0x04,0x04,0,
    // 0x5A 'Z'
    0x1F,0x01,0x02,0x04,0x08,0x10,0x1F,0,
    // 0x5B '['
    0x0E,0x08,0x08,0x08,0x08,0x08,0x0E,0,
    // 0x5C '\\'
    0x10,0x10,0x08,0x04,0x02,0x01,0x01,0,
    // 0x5D ']'
    0x0E,0x02,0x02,0x02,0x02,0x02,0x0E,0,
    // 0x5E '^'
    0x04,0x0A,0x11,0,0,0,0,0,
    // 0x5F '_'
    0,0,0,0,0,0,0x1F,0,
    // 0x60 '`'
    0x08,0x04,0x02,0,0,0,0,0,
    // The lowercase range $61-$7A isn't backed by per-glyph patterns yet;
    // resolveGlyph() falls back to the uppercase glyph when a //e program
    // writes a lowercase byte. Drop a real //e character ROM into
    // roms/apple2e_char.rom (a ][+'s: roms/apple2_char.rom) for accurate lowercase rendering.
};

bool Apple2Display::textFlashPhase(const Memory& mem)
{
    // [B] Sather, Understanding the Apple IIe, p. 3-19 Table 3.3 (page image):
    // "Flash cycle 1.87 Hz, Vertical freq./32" — 16 frames a phase; [D] MAME PR #14554, checked on a real //e. ][/][+:
    // [B] Apple, Addendum to the Apple II Reference Manual (031-0004-C), Fig. 22-6 (page image):
    // 555 B3, R12 12K, R13 3.3M, C15 0.1 uF: kFlash555HalfPeriod. UtA II's "2 Hz" (p. 8-16) is rounded.
    // Emulated time, so a paused machine freezes it and the speed menu's
    // pacing scales it with everything else (CLAUDE.md, the universe rule).
    const auto& vt = pom2VideoTiming(mem.videoStandard());
    if (!mem.isIIE())
        return ((mem.videoNow() / static_cast<uint64_t>(vt.cpuClockHz * kFlash555HalfPeriod)) & 1u) != 0;
    const uint64_t emuFrame = mem.videoNow() / (65ull * static_cast<uint64_t>(vt.scanlinesPerFrame));
    return ((static_cast<uint32_t>(emuFrame) / kFlashHalfPeriodFrames) & 1u) != 0;
}

// Map a screen byte to a glyph row pattern + video attributes.
//   $00-$3F  inverse   ─ low 6 bits = char index (always inverse)
//   $40-$7F  flashing  ─ low 6 bits = char index (alternates inverse/normal
//                        at ~2 Hz: drives the Monitor cursor blink and
//                        any inverse-blinking spaces left behind by
//                        Applesoft when it moves to a new line). On IIe
//                        with ALTCHAR=on, this range becomes mousetext
//                        (non-flashing, from the ROM's own $40-$7F glyph slots).
//   $80-$FF  normal    ─ low 7 bits = ASCII (//e exposes lowercase here)
static void resolveGlyph(uint8_t screenByte, uint8_t out[8],
                         bool& invert, bool& flash)
{
    uint8_t ascii;
    flash = false;
    if (screenByte & 0x80) {
        invert = false;   // $80-$9F are @A-Z[\]^_ (the $C0 glyphs), not a box
        ascii  = static_cast<uint8_t>((screenByte & 0x60) == 0 ? (screenByte & 0x1F) + 0x40 : screenByte & 0x7F);
    } else {
        invert = true;
        flash  = (screenByte & 0x40) != 0;   // bit 6 set → FLASH attribute
        const uint8_t idx6 = screenByte & 0x3F;
        ascii = (idx6 < 0x20) ? static_cast<uint8_t>(0x40 + idx6) : idx6;
    }

    // Lowercase fallback to uppercase while no character ROM is loaded.
    if (ascii >= 0x61 && ascii <= 0x7A) ascii = static_cast<uint8_t>(ascii - 0x20);

    // kAscii5x7 spans 0x20-0x7F (96 entries). Entries 0x61-0x7F are
    // zero-filled today (lowercase + a few punct glyphs not authored
    // yet); rendering them as blank cells is still preferable to the
    // box placeholder for chars that real Apple II text would draw.
    if (ascii >= 0x20 && ascii <= 0x7F) {
        std::memcpy(out, &kAscii5x7[(ascii - 0x20) * 8], 8);
    } else {
        const uint8_t box[8] = { 0x1F, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1F, 0 };
        std::memcpy(out, box, 8);
    }
}

// Char-ROM-backed glyph resolver. The ROM has been pre-processed at
// load time (`Memory::loadCharRom`) into AppleWin-style csbits format:
//
//   * Each byte = one displayed row of 7 pixels.
//   * Bit 0 = leftmost pixel, bit 6 = rightmost; 1 = lit pixel.
//   * Codes $00-$3F (inverse range) are pre-flipped to look like inverse
//     video already (white BG with dark glyph). Codes $80-$FF (normal)
//     are stored as normal video (dark BG with white glyph). Codes
//     $40-$7F (flashing) of a 2 KB part hold the normal-looking pattern,
//     XORed with 0x7F in the second phase; a 4 KB set: lookupCsbitsGlyph.
//   * IIe ALTCHAR additions (4 KB ROM only): codes $40-$7F select their own
//     glyph slots. Stock sets store inverse lowercase at $60-$7F.
//   * 2 KB ROMs use their dumped glyphs directly, including any repeated
//     glyph ranges; no renderer-side lowercase fold is applied.
//
// The renderer reads each row's 7 pixels by `(row >> i) & 1` for i=0..6.
struct GlyphLookup {
    uint8_t bytes[8];
    bool    invert = false;   // second flash phase of a 2 KB part
};

// The code whose glyph a //e (4 KB set) shows for `c`.
// [B] Sather, Understanding the Apple IIe, p. 8-13 and Table 8.3 p. 8-14
// (page images): "Flashing text is mechanized by switching the RA10 and RA9
// address between 00 and 10", so $40-$7F with ALTCHRSET off alternates the
// glyphs $00-$3F and $80-$BF, all eight bits. Stock sets hold complements
// there, a custom one need not (French Touch's Block ASCII, bank 0).
static std::size_t iieGlyphCode(uint8_t c, bool altCharSet, bool flashPhase)
{
    return !altCharSet && (c & 0xC0u) == 0x40u ? (c & 0x3Fu) | (flashPhase ? 0x80u : 0u) : c;
}

static GlyphLookup lookupCsbitsGlyph(uint8_t screenByte, const uint8_t* charRom,
                                     std::size_t charRomSize, bool altCharSet, bool flashPhase)
{
    GlyphLookup g{};
    if (charRomSize < 2048) { return g; }

    // NO lowercase fold. [B] Videx Lower Case Chip manual (Nov 1980) pp. 4-1/4-2 (text layer),
    // the original Apple map: 64 glyphs, so $E1 ('a') shows the glyph at $21 ('!'),
    // NOT the 'A' at $C1 — "Characters 80 - BF are identical to
    // characters C0 - FF", and exactly what the 2 KB dump holds
    // (videx_lowercase_char_rom asserts $E1 == $A1 at the ROM level). Folding
    // a-z onto A-Z here overrode the dump and drew letters where real hardware,
    // MAME and AppleWin all draw punctuation. Whatever the dump has at the
    // code IS what the screen shows.

    // [C] ReActive's alternate $7F and Block ASCII's $60-$7F have
    // independent patterns in the ROM. Stock ROMs commonly store complements
    // of $E0-$FF there. Read the selected glyph directly in alternate mode.
    std::size_t code = screenByte;
    if (charRomSize >= 4096) code = iieGlyphCode(screenByte, altCharSet, flashPhase);
    else g.invert = flashPhase && (screenByte & 0xC0u) == 0x40u;

    const std::size_t off = code * 8;
    for (int i = 0; i < 8; ++i) {
        g.bytes[i] = (off + i < charRomSize) ? charRom[off + i] & 0x7Fu : 0;
    }
    return g;
}

// Unified glyph-row resolver shared by every text painter (40/80-col
// framebuffer, Chat Mauve fg/bg colour text, and the composite-signal
// generator). Returns the cell's 8 rows as 7-bit lit masks: bit `gx`
// (0 = leftmost) set ⇔ pixel gx is lit, with inverse + flash already
// applied. Both the char-ROM (csbits) path and the built-in 5×7 fallback
// collapse onto this one representation, so each call site is reduced to a
// plain `(rows[gy] >> gx) & 1` read instead of re-deriving the glyph bits.
static std::array<uint8_t, 8> glyphRows7(uint8_t screenByte,
                                         const uint8_t* charRom,
                                         std::size_t charRomSize,
                                         bool useCharRom, bool altCharSet,
                                         bool flashPhase)
{
    std::array<uint8_t, 8> rows{};
    if (useCharRom) {
        const auto g = lookupCsbitsGlyph(screenByte, charRom, charRomSize, altCharSet, flashPhase);
        for (int gy = 0; gy < 8; ++gy) {
            rows[gy] = static_cast<uint8_t>(g.bytes[gy] ^ (g.invert ? 0x7Fu : 0u));
        }
    } else {
        uint8_t glyph[8];
        bool invert = false, flash = false;
        resolveGlyph(screenByte, glyph, invert, flash);
        if (flash && flashPhase) invert = !invert;
        for (int gy = 0; gy < 8; ++gy) {
            const uint8_t row8 = glyph[gy];
            uint8_t bits = 0;
            for (int gx = 0; gx < 7; ++gx) {
                bool lit = (gx >= 1 && gx <= 5) && ((row8 >> (5 - gx)) & 1);
                if (invert) lit = !lit;
                if (lit) bits |= static_cast<uint8_t>(1u << gx);
            }
            rows[gy] = bits;
        }
    }
    return rows;
}

uint8_t Apple2Display::text40Pattern(const Memory& mem, const Memory::DisplayState& st,
                                     uint8_t screenByte, int gy) const
{
    const auto rows = glyphRows7(screenByte, mem.charRomBankData(st.an2), mem.charRomActiveSize(),
                                 mem.charRomActiveSize() >= 2048, st.altChar, flashPhase_);
    // [C] //e video ROM 342-0265-A as dumped (roms/apple2e_char.rom): the
    // eighth bit is set on every NORMAL pattern and clear on every INVERSE
    // one, the same on all eight rows of a glyph, so the eighth dot is the
    // cell's background. A 4 KB set is read there, after loadCharRom's
    // inversion (set = lit), from the code iieGlyphCode chooses ([B] there:
    // flash reads the whole other pattern, its eighth bit included); not from
    // the glyph's eighth row, which is not blank on 13 of that ROM's codes
    // ('_' at $1F, $9F and $DF, ten MouseText glyphs). [F] Without a 4 KB set
    // (POM2's built-in font, a 2 KB dump): the eighth row's first dot.
    const uint8_t* rom = mem.charRomBankData(st.an2);
    if (mem.charRomActiveSize() >= 4096 && rom) {
        const std::size_t code = iieGlyphCode(screenByte, st.altChar, flashPhase_);
        const unsigned eighth = (rom[code * 8 + static_cast<std::size_t>(gy & 7)] >> 7) & 1u;
        return static_cast<uint8_t>(rows[gy & 7] | (eighth << 7));
    }
    return static_cast<uint8_t>(rows[gy & 7] | ((rows[7] & 1u) << 7));
}

namespace {

// Phosphor for the monochrome modes. RGB is the fully-lit colour
// (luminance 1.0); decay is the per-frame multiplier on the history buffer
// (0.0 = no afterglow, 1.0 = freeze). Selected by an explicit switch on the
// mode (phosphorFor), NOT by indexing a table with the HiResMode enum's
// integer value — the old table forced every new enumerator to be appended
// at the end to stay aligned (a fragile, silent coupling). Non-mono modes
// return the white reference tint as a harmless default; only the mono
// paths actually consult it. This is the seed of the Phase-2 "tint" effect
// layer: phosphor becomes an axis independent of the colour decoder.
// (Lives above the lo-res painters since 2026-07-12 — their mono branches
// consult it too.)
//
// The GREEN tint and afterglow are a chosen LOOK, not a model of P31 (the
// owner's call, kept as they are):
// [B] Apple Monitor II User's Manual (1982), Specifications A.5: "Phosphor:
//     P31 (green)"; Apple II Monochrome Monitors sheet (Sept. 1988): the
//     Monochrome Monitor IIe is "Green phosphor (EIA Type P31)", the //c's
//     Monochrome Monitor "White phosphor (EIA Type P4)".
// [B] Phosphor Technology Ltd, CRT phosphor table (phosphor-technology.com/
//     crt-phosphors, read 2026-12-10): P31-GH (ZnS:Cu) CIE x 0.287, y 0.521
//     — about #3DFF6F in sRGB (computed). POM2 paints #33FF33 (x 0.301,
//     y 0.578, computed); the CIE pair this line once quoted, 0.280/0.595,
//     had no source and lies outside sRGB.
// [B] Tektronix C-50 camera manual 070-1011-03, Table 3-1: P31 decays to
//     0.1 % in 32 ms (peak 530 nm) — a factor of about 0.03 per 60 Hz frame.
//     POM2's 0.85 per frame takes 42.5 frames (~0.7 s at 60 Hz) to reach
//     0.1 %: some twenty times P31's afterglow, a look and not the tube.
// [B] Apple Service, Monitor III (Oct. 1988) p. 1.3 (page image): its phosphor
//     differs from the Monitor II's, which flickers in the Apple III's
//     interlace mode. [F] Its type and decay: not named.
// [E] The amber tint and its 0.96 decay are a chosen LOOK too: no document
//     names the phosphor of an Apple amber tube. [B] US 4,405,880 (Google text):
//     a display orange, x 0.550 y 0.440, falls to 10 % in "at least 35" ms; 0.96 takes 0.94 s.
struct Phosphor { uint8_t r, g, b; float decay; };
inline constexpr Phosphor kPhosphorWhite = { 0xFF, 0xFF, 0xFF, 0.00f };
inline constexpr Phosphor kPhosphorGreen = { 0x33, 0xFF, 0x33, 0.85f }; // a look; P31 is above
inline constexpr Phosphor kPhosphorAmber = { 0xFF, 0xB0, 0x00, 0.96f }; // a look [E]

inline Phosphor phosphorFor(Apple2Display::HiResMode m)
{
    switch (m) {
        case Apple2Display::HiResMode::MonoGreen: return kPhosphorGreen;
        case Apple2Display::HiResMode::MonoAmber: return kPhosphorAmber;
        default:                                  return kPhosphorWhite;
    }
}

// Lit/unlit colours for the crisp text painters. On a monochrome pipeline the
// glyphs must wear the SAME phosphor tint the graphics painters apply, or a
// green/amber session shows a white text screen (and a MIXED frame shows green
// graphics above white text). Tint only, no persistence history: text is
// repaint-skipped by staticTextFrameUnchanged, which a decaying history would
// contradict.
inline uint32_t textLitColor(Apple2Display::HiResMode m)
{
    switch (m) {
        case Apple2Display::HiResMode::MonoGreen:
        case Apple2Display::HiResMode::MonoAmber:
        case Apple2Display::HiResMode::MonoWhite: {
            const Phosphor p = phosphorFor(m);
            return (uint32_t(0xFF) << 24) | (uint32_t(p.b) << 16)
                 | (uint32_t(p.g) << 8) | uint32_t(p.r);
        }
        default: return 0xFFFFFFFFu;
    }
}

} // namespace

void Apple2Display::renderText(Memory& mem, const Memory::DisplayState& state,
                               int firstRow, int lastRow, int col0, int col1,
                               int clipY0, int clipY1)
{
    col0 = std::max(0, col0);
    col1 = std::min(40, col1);
    if (col0 >= col1) return;
    // IIe scanner routing for text/lo-res page 1 ($0400-$07FF):
    // [B] Sather IIe p. 8-26 (page image): the aux data "is not used unless 80COL is set" —
    // 40-column text always displays MAIN page 1; the //e video scanner only
    // multiplexes aux RAM in 80-column mode (renderText80) — NOT here. The
    // page-1/page-2 base is already chosen by videoTextPage2() = page2 &&
    // !80store (MAME use_page_2(), :411); reading that base from aux when
    // 80STORE+PAGE2 was a bug that showed aux garbage for 40-col programs
    // page-flipping via 80STORE.
    const uint8_t* ram = mem.data();

    // Flash phase: 0 = invert as-stored, 1 = flip back to normal. Toggles
    // every kFlashHalfPeriodFrames (16) frames on a //e → 32-frame cycle (1.875 Hz at 60 Hz, 1.56 Hz at 50 Hz; a ][ / ][+ its 2.18 Hz 555),
    // matching MAME IIe's `frame_number() & 0x10` and AppleWin's
    // `(++counter & 0xF)==0`.
    const bool flashPhase = flashPhase_;

    // Char ROM path: when a real character ROM is loaded, render each
    // cell as 7 actual pixels from the ROM (bit 0 = leftmost). 2 KB ROM
    // = II/II+ standard (no mousetext); 4 KB+ = IIe (ALTCHAR=on reads
    // the ROM's own $40-$7F slots: MouseText, inverse lower case).
    const bool useCharRom  = mem.charRomActiveSize() >= 2048;
    const bool altCharSet  = state.altChar;
    const uint32_t litColor = textLitColor(hiResMode);

    for (int row = firstRow; row < lastRow; ++row) {
        const uint16_t rowAddr = textRowAddress(row, videoTextPage2(state));
        for (int col = col0; col < col1; ++col) {
            const uint8_t src = ram[rowAddr + col];
            const int cellX = col * 7;
            const int cellY = row * 8;

            const auto rows = glyphRows7(src, mem.charRomBankData(state.an2), mem.charRomActiveSize(),
                                         useCharRom, altCharSet, flashPhase);
            for (int gy = 0; gy < 8; ++gy) {
                const int y = cellY + gy;
                if (y < clipY0 || y >= clipY1) continue;   // beam-split clip
                for (int gx = 0; gx < 7; ++gx)
                    frame[y * kWidth + (cellX + gx)] =
                        ((rows[gy] >> gx) & 1u) ? litColor : 0xFF000000u;
            }
        }
    }
}

// Le Chat Mauve / Video-7 "foreground-background" colored TEXT mode.
// Mirror of renderText's glyph generation, but each cell is painted at
// 560-dot density into `frame80` with per-cell colours pulled from aux RAM.
// [D] MAME `apple2video.cpp` @ e1479b7a, text_update :788-791 selects this
// path on
//   (IIE||PRAVETZ_8C) && rgb_monitor() && m_dhires && !m_80col
// and render_line_color_array :571-583 does the colouring: the 7-bit glyph
// is doubled to 14 dots; a set dot picks the aux byte's high nibble
// (foreground), a clear dot the low nibble (background) — both lo-res
// palette indices. That is the Video-7 order; the Eve's TXT16 is the other
// way round ([B] Eve manual IV-2.2, III-2) — `auxHiIsForeground`.
void Apple2Display::renderTextChatMauveFgBg(Memory& mem,
                                            const Memory::DisplayState& state,
                                            int firstRow, int lastRow,
                                            int clipY0, int clipY1,
                                            bool auxHiIsForeground)
{
    const uint8_t* ram = mem.data();
    const uint8_t* aux = auxRam ? auxRam : ram;
    const bool flashPhase = flashPhase_;

    const bool  useCharRom = mem.charRomActiveSize() >= 2048;
    const bool  altCharSet = state.altChar;

    for (int row = firstRow; row < lastRow; ++row) {
        const uint16_t rowAddr = textRowAddress(row, videoTextPage2(state));
        const int cellY = row * 8;
        for (int col = 0; col < 40; ++col) {
            // Char code from main RAM; fg/bg attribute from aux at the same
            // text address (MAME: char = m_ram_ptr[address], colours =
            // aux_page[aux_address]).
            const uint8_t src    = ram[rowAddr + col];
            const uint8_t attr   = aux[rowAddr + col];
            const uint32_t hi = pom2::video::kChatMauveLoResPalette[(attr >> 4) & 0x0Fu];
            const uint32_t lo = pom2::video::kChatMauveLoResPalette[attr & 0x0Fu];
            const uint32_t fg = auxHiIsForeground ? hi : lo;   // Video-7 : Eve TXT16
            const uint32_t bg = auxHiIsForeground ? lo : hi;

            // Resolve the glyph into a uniform 7-bit row (bit i = pixel i,
            // bit 0 = leftmost, 1 = lit) with invert/flash already applied,
            // so the 14-dot widening below is shared by both font paths.
            const auto glyphRows = glyphRows7(src, mem.charRomBankData(state.an2), mem.charRomActiveSize(),
                                              useCharRom, altCharSet, flashPhase);

            for (int gy = 0; gy < 8; ++gy) {
                const int y = cellY + gy;
                if (y < clipY0 || y >= clipY1) continue;   // beam-split clip
                const uint8_t bits = glyphRows[gy];
                uint32_t* outRow = frame80.data()
                    + static_cast<size_t>(y) * kWidth80;
                // Double each glyph pixel to two dots (MAME double_7_bits).
                for (int d = 0; d < 14; ++d)
                    outRow[col * 14 + d] = ((bits >> (d >> 1)) & 1u) ? fg : bg;
            }
        }
    }
}

// ─── Lo-res mode ──────────────────────────────────────────────────────────

// [D] MAME `apple2video.cpp:980-1002` @ mame0289 (`apple2_palette[]`), from the
// "Apple II Video Display Theory" spreadsheet (read 2026-12-24), a derivation, not
// a measurement. p0-p3 = the nibble's bits: Y = lit / 4, V = (p0 - p2) / (4 sqrt 2),
// U = (p1 - p3) / (4 sqrt 2), R = Y + V / 0.877, B = Y + U / 0.492: all 16 entries exactly.
// Its author marks these "Linear?" beside a "Gamma-Corrected?" set. [B] Hue order and equal
// greys: Sather, Understanding the Apple IIe, p. 8-28 (page image). Settled by: a colorimeter
// on a composite monitor. The same 16 indices drive the artefact LUT in renderHiRes().
const uint32_t Apple2Display::kLoResPalette[16] = {
    0xFF000000, //  0 Black
    0xFF400BA7, //  1 Dark Red       rgb(0xa7, 0x0b, 0x40)
    0xFFF71C40, //  2 Dark Blue      rgb(0x40, 0x1c, 0xf7)
    0xFFFF28E6, //  3 Purple         rgb(0xe6, 0x28, 0xff)
    0xFF407400, //  4 Dark Green     rgb(0x00, 0x74, 0x40)
    0xFF808080, //  5 Dark Gray      rgb(0x80, 0x80, 0x80)
    0xFFFF9019, //  6 Medium Blue    rgb(0x19, 0x90, 0xff)
    0xFFFF9CBF, //  7 Light Blue     rgb(0xbf, 0x9c, 0xff)
    0xFF006340, //  8 Brown          rgb(0x40, 0x63, 0x00)
    0xFF006FE6, //  9 Orange         rgb(0xe6, 0x6f, 0x00)
    0xFF808080, // 10 Light Gray     rgb(0x80, 0x80, 0x80)  ← same as 5 in NTSC
    0xFFBF8BFF, // 11 Pink           rgb(0xff, 0x8b, 0xbf)
    0xFF00D719, // 12 Light Green    rgb(0x19, 0xd7, 0x00)
    0xFF08E3BF, // 13 Yellow         rgb(0xbf, 0xe3, 0x08)
    0xFFBFF458, // 14 Aquamarine     rgb(0x58, 0xf4, 0xbf)
    0xFFFFFFFF, // 15 White
};

bool Apple2Display::palEncoderFor(const Memory& mem)
{
    return pom2::palenc::fittedTo(mem.videoStandard() == VideoStandard::PAL,
                                  mem.isIIE() && !mem.isIIcClass());
}

// A PAL //e re-encodes its colour (PalColourEncoder.h): the same 16 words,
// other colours. Every composite painter indexes this, never the table above.
const uint32_t* Apple2Display::compositePalette() const
{
    return cardLoResPalette_ ? cardLoResPalette_ : palEncoder_ ? pom2::palenc::palette().data() : kLoResPalette;
}



void Apple2Display::renderLoRes(Memory& mem, const Memory::DisplayState& state,
                                int firstRow, int lastRow, int col0, int col1,
                                int clipY0, int clipY1)
{
    col0 = std::max(0, col0);
    col1 = std::min(40, col1);
    if (col0 >= col1) return;
    if (sevenMLores(mem, state) && !(hiResMode == HiResMode::ChatMauveRGB && chatMauve)) {
        renderSevenMLores(mem, state, firstRow, lastRow, col0, col1, clipY0, clipY1);
        return;
    }
    // 40 columns × 48 rows of 7×4 FLAT blocks, as [D] MAME's default @ mame0289. A
    // simplification: [B] on a composite monitor different colours meet in a fringe (UtAIIe
    // p. 8-28, page image: 7 then 8 "produces a violet border"); OE and AppleWin modes show it.
    // Lo-res always displays MAIN page 1 — the scanner only reads aux in
    // 80-column/double modes (see renderText). page2 base via
    // videoTextPage2(). (Reading aux under 80STORE+PAGE2 was a bug.)
    const uint8_t* ram = mem.data();

    // Palette selection. ChatMauveRGB swaps in the 16-colour Péritel
    // table — same indices, but indices 5 and 10 are now visibly distinct
    // grays (where the NTSC //gs-corrected default merges them onto a
    // single neutral). The "Chat Mauve trademark" actually shows up here,
    // not in HGR.
    const bool useChatMauve = (hiResMode == HiResMode::ChatMauveRGB) && (chatMauve != nullptr);
    const uint32_t* palette = useChatMauve ? chatMauvePalette() : compositePalette();

    // Each lo-res row corresponds to half a text row (4 scanlines).
    for (int blockRow = firstRow; blockRow < lastRow; ++blockRow) {
        const int textRow = blockRow / 2;
        const bool upperHalf = (blockRow % 2 == 0);
        const uint16_t rowAddr = textRowAddress(textRow, videoTextPage2(state));
        for (int col = col0; col < col1; ++col) {
            const uint8_t b = ram[rowAddr + col];
            // [B] Apple Extended 80-Column Text/AppleColor Adaptor Card manual ch. 5 p. 47: the low-order
            // nibble "is positioned above"; UtAIIe p. 8-27: VID3-0 "the upper block" (page images). [C] PLOT too.
            const uint8_t nibble = upperHalf ? (b & 0x0F) : (b >> 4);
            const uint32_t rgb = palette[nibble];
            const int x0 = col * 7;
            const int y0 = blockRow * 4;
            for (int dy = 0; dy < 4; ++dy) {
                const int y = y0 + dy;
                if (y < clipY0 || y >= clipY1) continue;   // beam-split clip
                for (int dx = 0; dx < 7; ++dx)
                    frame[y * kWidth + (x0 + dx)] = rgb;
            }
        }
    }
}

// ─── Double lo-res (DLGR) ─────────────────────────────────────────────────
//
// 80-column lo-res: aux RAM supplies the EVEN 7-dot half of each column (its nibble
// rotated left 1), main RAM the ODD half — [B] Sather, Understanding the Apple IIe, Table
// 8.11 p. 8-31 (page image), all 16 rows; [D] MAME `lores_update<Double>` @ mame0289. Output
// is the 560-wide frame80. Marginal //e mode (rare demos/utilities); without
// this the //e fell back to a plausible 40-col lo-res from main RAM only.
void Apple2Display::renderLoResDouble(Memory& mem,
                                      const Memory::DisplayState& state,
                                      int firstRow, int lastRow,
                                      int clipY0, int clipY1)
{
    const uint8_t* ram = mem.data();
    const uint8_t* aux = auxRam ? auxRam : ram;   // fall back to main if no aux
    const bool useChatMauve = (hiResMode == HiResMode::ChatMauveRGB) && (chatMauve != nullptr);
    const uint32_t* palette = useChatMauve ? chatMauvePalette() : compositePalette();
    auto rotl4 = [](uint8_t n) -> uint8_t {
        return static_cast<uint8_t>(((n << 1) | (n >> 3)) & 0x0F);
    };

    // Monochrome: like single lo-res, each nibble displays as its repeating
    // 4-bit pattern at the 14.318 MHz dot clock — one 560-wide dot per sample,
    // pattern indexed at the ABSOLUTE sample position (same rule as
    // fillCompositeSignal's paintLoResDouble; the pattern generator is locked
    // to the subcarrier, not restarted per 7-dot half-cell).
    //
    // [C] The phases are the //e video ROM's own (342-0265-A, every byte and column compared
    // 2026-12-30). [B] Sather IIe pp. 8-12, 8-27 (page images): rotated two bits when H0 = 1.
    // [D] MAME `lores_update<Double>` (apple2video.cpp:719-720 @ mame0289), the same:
    //     aux  = (NIBBLE(vaux) * 0x111) & 0x007f    → dot absX = aNib[absX & 3]
    //     main = (NIBBLE(vram) * 0x0880) & 0x3f80   → dot absX = mNib[(absX+1) & 3]
    // (the odd-column `>>2` / `0x2220` variants are the same two rules
    // re-aligned to the absolute 4-sample grid, since 14 ≡ 2 mod 4).
    // The `rotl4` that the COLOUR path applies to the aux nibble is the
    // colour that stream demodulates to — MAME's own square filter turns
    // aNib[absX&3] into rotl4(aNib,1) ([C] AppleColor demo $A89F: aux stored ror 1) — so applying it to the BIT STREAM as
    // well rotated every DLGR hue by a further 90° and shifted the mono
    // picture one 560-dot column right.
    const bool monochrome = (hiResMode == HiResMode::MonoWhite ||
                             hiResMode == HiResMode::MonoGreen ||
                             hiResMode == HiResMode::MonoAmber);
    const Phosphor phos = phosphorFor(hiResMode);
    if (monochrome) phosphorAlive_ = true;

    for (int blockRow = firstRow; blockRow < lastRow; ++blockRow) {
        const int  textRow   = blockRow / 2;
        const bool upperHalf = (blockRow % 2 == 0);
        const uint16_t rowAddr = textRowAddress(textRow, videoTextPage2(state));
        for (int col = 0; col < 40; ++col) {
            const uint8_t mb = ram[rowAddr + col];
            const uint8_t ab = aux[rowAddr + col];
            const uint8_t mNib = upperHalf ? (mb & 0x0F) : (mb >> 4);
            const uint8_t aNib = upperHalf ? (ab & 0x0F) : (ab >> 4);
            const uint32_t auxRgb  = palette[rotl4(aNib)];
            const uint32_t mainRgb = palette[mNib];
            const int x0 = col * 14;
            const int y0 = blockRow * 4;
            for (int dy = 0; dy < 4; ++dy) {
                const int y = y0 + dy;
                if (y < clipY0 || y >= clipY1) continue;   // beam-split clip
                uint32_t* row = frame80.data()
                              + static_cast<size_t>(y) * kWidth80 + x0;
                if (monochrome) {
                    uint8_t* histRow = persistenceL80.data()
                                     + static_cast<size_t>(y) * kWidth80 + x0;
                    for (int dx = 0; dx < 14; ++dx) {
                        const int absX = x0 + dx;
                        const int bit = (dx < 7)
                            ? ((aNib >> ( absX      & 3)) & 1)
                            : ((mNib >> ((absX + 1) & 3)) & 1);
                        const int target = bit ? 255 : 0;
                        const int merged = std::max(target, static_cast<int>(histRow[dx]));
                        histRow[dx] = static_cast<uint8_t>(merged);
                        const uint32_t r = (static_cast<uint32_t>(phos.r) * merged + 127) / 255;
                        const uint32_t g = (static_cast<uint32_t>(phos.g) * merged + 127) / 255;
                        const uint32_t bl = (static_cast<uint32_t>(phos.b) * merged + 127) / 255;
                        row[dx] = (uint32_t(0xFF) << 24) | (bl << 16) | (g << 8) | r;
                    }
                    continue;
                }
                for (int dx = 0; dx < 7; ++dx) row[dx]     = auxRgb;
                for (int dx = 0; dx < 7; ++dx) row[7 + dx] = mainRgb;
            }
        }
    }
}

// ─── Hi-res mode ──────────────────────────────────────────────────────────
//
// Colour decode: [D] MAME `apple2video.cpp:433-473` @ mame0289 (PR #10773, benrg), a
// scheme by run length and symmetry, four cases "somewhat arbitrarily" — not a measurement.
// Three building blocks:
//
//   1. **Bit doubler.** Each of the 7 visible HGR bits is duplicated to
//      give a 14-bit word per byte (40 bytes × 14 = 560 sub-pixels per
//      scanline at the master 14.32 MHz cadence).
//   2. **Half-dot delay (MSB).** When a byte's bit 7 is set, the entire
//      14-bit word is shifted left by 1 sub-pixel, with the *top* bit
//      of the previous byte's word feeding bit 0. [B] On a //e the
//      timing HAL loads the byte one 14M late (UtAIIe p. 8-22 notes 6
//      and 9; ~70 ns, 90° of chroma): "delayed extends undelayed, and
//      undelayed cuts off delayed" (p. 8-34; page images), so the
//      fringes at byte boundaries fall out for free.
//   3. **7-bit sliding window + 4-phase rotation.** A 7-bit window walks
//      the 14-bit-per-byte stream with 3 bits of left context. For each
//      sub-pixel position the window indexes a 128-entry static LUT
//      (verbatim from MAME); the LUT entry is a byte that packs four
//      4-bit "lo-res palette index" candidates, one per NTSC phase.
//      `rotl4b(byte, x)` extracts the candidate matching the current
//      absolute sub-pixel x mod 4. The 4-bit result is the lo-res
//      palette index — the artefact colour drops out of the same
//      16-colour table that drives `renderLoRes()`.
//
// Output is at 560 sub-pixels per scanline; we average pairs into 280
// framebuffer pixels (the chroma-bandwidth-limited downsample real
// CRTs perform optically).
//
// renderMonoGraphics retains all 560 dots, skipping the LUT and rotation
// — luminance only, multiplied by a phosphor tint. Persistence
// for amber rides on a per-pixel history × decay buffer.
//
// Convention: bit 0 of an HGR byte is the LEFTMOST pixel, bit 6 the
// RIGHTMOST, bit 7 the per-byte half-dot delay flag.

namespace {

// NTSC artifact-decode primitives (kStreamLen, kBitDoubler,
// kArtifactColorLut, rotl4b, buildHgrWordRow, buildBitStream, avgRgb) now
// live in Apple2VideoDecode.h (namespace pom2::a2v) — shared verbatim with
// the DHGR and composite-signal paths. They're in scope here via the
// file-level `using namespace pom2::a2v;` near the top of this file.

// (Phosphor + phosphorFor moved above renderLoRes — the lo-res mono paths
// need them too since 2026-07-12.)

} // namespace

void Apple2Display::renderHiRes(Memory& mem, const Memory::DisplayState& state,
                                int firstScanline, int lastScanline,
                                int writeCol0, int writeCol1)
{
    // Column window in 280-wide framebuffer pixels (each byte = 7 px). The
    // scanline is always decoded in full so the NTSC artifact sliding window
    // keeps its neighbour-byte context across the split; only the write-back
    // is clipped to [px0, px1). Default
    // (0, 40) → px0=0, px1=280, byte-identical to the pre-split behaviour.
    const int px0 = std::clamp(writeCol0, 0, 40) * 7;
    const int px1 = std::clamp(writeCol1, 0, 40) * 7;
    if (px0 >= px1) return;
    // Single hi-res always displays MAIN page 1. Aux HGR ($2000-$3FFF) is
    // only shown via DHGR (80COL+DHIRES, renderDhgr) — with 80COL off the
    // scanner never reads aux, so reading it under 80STORE+HIRES+PAGE2 was a
    // bug (showed aux garbage for single-HGR 80STORE page-flipping). page2
    // base via videoHgrPage2(). MAME hgr_update reads only m_ram_ptr (:848 @ mame0289).
    const uint8_t* ram = mem.data();

    // IIe, AN3 low + 80COL off: no half-dot delay, no orange-blue, as on a
    // rev-0 board. [B] UtAIIe p. 8-22 note 5 (page image): "FRCTXT' low
    // forces undelayed processing of HIRES40"; [D] MAME :827 @ mame0289 the
    // same. POM2's DHGR path is gated on `eightyCol`, so when this
    // function runs with `state.dhgr` true we are necessarily in
    // standard-HGR rev-0 territory (II+ always has `state.dhgr=false`).
    const uint8_t bit7Mask = state.dhgr ? uint8_t{0x7F} : uint8_t{0xFF};

    // Effective mode: ChatMauveRGB without a plugged card silently falls
    // back to NTSC (matches a real Apple II that's been pulled out of its
    // RGB adapter — the composite signal is still on the wire).
    // ColorCompositeOE also renders the NTSC LUT into `frame` as a
    // fallback — the real OE output comes from the shader in MainWindow
    // which consumes signalBuf, but if for any reason the shader isn't
    // available (no GL context yet) the visible framebuffer is
    // still a sensible composite-coloured image.
    HiResMode effMode = hiResMode;
    // With a card plugged, every single-HGR state is routed to the 560-dot
    // Chat Mauve painters before this function is reached
    // (renderInternalBandImpl); without one, ChatMauveRGB is composite on
    // the wire. Either way there is nothing for this 280-wide path to do
    // for the card — the pair-aligned decode it used to carry here was a
    // second, byte-level copy of the LCM rule and is gone.
    if (effMode == HiResMode::ChatMauveRGB) effMode = HiResMode::ColorNTSC;
    if (effMode == HiResMode::ColorCompositeOE ||
        effMode == HiResMode::ColorCompositeOECpu)        effMode = HiResMode::ColorNTSC;
    // ColorAppleWin never reaches renderHiRes on its own: render() sends
    // every frame that shows graphics to AppleWin's decoder (the painters
    // run only for a frame of full-screen TEXT). This branch fires on the
    // defensive fallback path where the signal couldn't be produced, so a
    // sensible NTSC framebuffer is still drawn.
    if (effMode == HiResMode::ColorAppleWin)              effMode = HiResMode::ColorNTSC;

    if (effMode == HiResMode::ColorNTSC
        || effMode == HiResMode::ColorCompMedium
        || effMode == HiResMode::ColorComp4Bit) {
        // [D] MAME-style 7-bit sliding-window decode. ContextBits = 3 leaves
        // the centre sub-pixel at bit 3 of the window, with 3 bits of
        // left context (the tail of the previous byte) and 3 bits of
        // right context (the head of the next byte) on either side.
        // Composite modes 0 / 1 use the artifact LUT (row 0 = canonical,
        // row 1 = medium-color-biased per MAME `apple2video.cpp:545-553 @ mame0289`).
        // Mode 2 is a 4-bit square filter: each 4-dot nibble in the
        // bit stream maps DIRECTLY to a palette index, no artifact
        // window (MAME `:554-561 @ mame0289` — `rotl4(w & 0x0f, x + is_80_column - 1)`).
        constexpr int kContextBits = 3;
        const int lutRow = (effMode == HiResMode::ColorCompMedium) ? 1 : 0;
        const bool squareFilter = (effMode == HiResMode::ColorComp4Bit);
        const uint8_t cacheKey = static_cast<uint8_t>(lutRow | (squareFilter ? 2 : 0) |
                                                      (palEncoder_ ? 4 : 0));

        // Decode tables, built once. They fold the three per-sub-pixel
        // steps of the original loop — artifact LUT, `rotl4b` phase select,
        // lo-res palette — and the per-pixel `avgRgb` pair average into two
        // lookups, and are computed WITH those same functions so the output
        // is bit-identical (pom2_bench framebuffer hash is the check):
        //   phaseIdx[row][w & 0x7F][absX & 3] = rotl4b(LUT[row][w], absX)
        //   squareIdx[nibble][(absX - 1) & 3] = rotl4b(nibble | nibble << 4, absX - 1)
        //   pairAvg[a][b]                     = avgRgb(palette[a], palette[b])
        // rotl4b only looks at `count & 3`, which is why the phase dimension
        // is 4 — and why absX - 1 at absX = 0 (wraps to 3) needs no special
        // case: (unsigned)(-1) & 3 == 3 in both the table and the original.
        struct Tables {
            uint8_t  phaseIdx[2][128][4];
            uint8_t  squareIdx[16][4];
            uint32_t pairAvg[2][16][16];   // [PAL //e encoder?]
            Tables() {
                for (int r = 0; r < 2; ++r)
                    for (unsigned w = 0; w < 128; ++w)
                        for (unsigned ph = 0; ph < 4; ++ph)
                            phaseIdx[r][w][ph] = static_cast<uint8_t>(
                                rotl4b(kArtifactColorLut[r][w], ph));
                for (unsigned n = 0; n < 16; ++n)
                    for (unsigned ph = 0; ph < 4; ++ph)
                        squareIdx[n][ph] = static_cast<uint8_t>(
                            rotl4b(static_cast<uint8_t>(n | (n << 4)), ph));
                const uint32_t* pal = pom2::palenc::palette().data();
                for (unsigned a = 0; a < 16; ++a)
                    for (unsigned b = 0; b < 16; ++b) {
                        pairAvg[0][a][b] = avgRgb(kLoResPalette[a], kLoResPalette[b]);
                        pairAvg[1][a][b] = avgRgb(pal[a], pal[b]);
                    }
            }
        };
        static const Tables T;

        uint16_t words[40];
        uint8_t  idx[kStreamLen];   // lo-res palette index per sub-pixel

        for (int y = firstScanline; y < lastScanline; ++y) {
            const uint16_t rowAddr = hgrRowAddress(y, videoHgrPage2(state));
            if (hgrRowsOverride_) buildHgrWordRow(hgrRowsOverride_ + y * 40, 0, words, bit7Mask);
            else buildHgrWordRow(ram, rowAddr, words, bit7Mask, hblDot(mem, state, y));

            uint32_t* outRow = frame.data() + static_cast<size_t>(y) * kWidth;
            HgrRowCache& rc = hgrRowCache_[static_cast<size_t>(y)];
            if (rc.valid && rc.key == cacheKey
                && std::memcmp(rc.words, words, sizeof(words)) == 0) {
                std::memcpy(outRow + px0, rc.out.data() + px0,
                            static_cast<size_t>(px1 - px0) * sizeof(uint32_t));
                continue;
            }

            // Scanline's 560 sub-pixels via incremental window. `w`
            // accumulates up to (3 + 14 + 14) = 31 bits — fits in a
            // uint32_t. Each iteration consumes one bit (`>>= 1`). Nothing follows column 39: [B]
            // a //e cuts a delayed last dot in half, orange → dark brown (UtAIIe p. 8-34, page image).
            // A ][: hblDot (_Beam.cpp) has the two readings.
            uint32_t w = static_cast<uint32_t>(words[0]) << kContextBits;
            if (squareFilter) {
                // [D] 4-bit square filter — literal port of MAME
                // composite_color_mode 2: rotl4(w & 0x0f,
                // x + is_80_column - 1) (apple2video.cpp:554-561 @ mame0289).
                // is_80_column = 0 for HGR, so the rotation is
                // absX - 1. POM2's window carries kContextBits of LEFT
                // context; MAME's current 4 dots sit one bit lower than
                // the LUT window, so the nibble is (w >> kContextBits-1)
                // — NOT (w >> kContextBits). The two corrections must go
                // together: matched against a MAME oracle this is
                // bit-exact (0/2.2M dots), whereas (>>kContextBits,absX)
                // diverged on ~50% of interior dots.
                for (int col = 0; col < 40; ++col) {
                    if (col + 1 < 40)
                        w |= static_cast<uint32_t>(words[col + 1]) << (14 + kContextBits);
                    for (int b = 0; b < 14; ++b) {
                        const int absX = col * 14 + b;
                        const unsigned nibble = (w >> (kContextBits - 1)) & 0x0Fu;
                        idx[absX] = T.squareIdx[nibble][static_cast<unsigned>(absX - 1) & 3u];
                        w >>= 1;
                    }
                }
            } else {
                const auto& phase = T.phaseIdx[lutRow];
                for (int col = 0; col < 40; ++col) {
                    if (col + 1 < 40)
                        w |= static_cast<uint32_t>(words[col + 1]) << (14 + kContextBits);
                    for (int b = 0; b < 14; ++b) {
                        const int absX = col * 14 + b;
                        idx[absX] = phase[w & 0x7Fu][static_cast<unsigned>(absX) & 3u];
                        w >>= 1;
                    }
                }
            }

            // Downsample 560 sub-pixels → 280 framebuffer pixels by
            // pair averaging. This is the optical chroma-bandwidth-limit
            // a real CRT applies (no 14 MHz alias). The full row is
            // decoded (the cache holds whole rows); only the write-back
            // below is clipped to [px0, px1).
            for (int x = 0; x < kWidth; ++x)
                rc.out[static_cast<size_t>(x)] = T.pairAvg[palEncoder_][idx[2 * x]][idx[2 * x + 1]];
            std::memcpy(rc.words, words, sizeof(words));
            rc.key   = cacheKey;
            rc.valid = true;

            std::memcpy(outRow + px0, rc.out.data() + px0,
                        static_cast<size_t>(px1 - px0) * sizeof(uint32_t));
        }
        return;
    }

}

void Apple2Display::renderMonoGraphics(Memory& mem, const Memory::DisplayState& state,
                                       int firstScanline, int lastScanline)
{
    // All 14 dots a byte, the bit-7 delay included, before monitor effects. [B] Lo-res:
    // the nibble repeated, turned two dots in odd columns, so its phase is absolute (UtAIIe
    // p. 8-27, Table 8.10, page image). [D] MAME apple2video.cpp:520-542, 814-880 @ mame0289.
    uint8_t stream[kStreamLen];
    const Phosphor phos = phosphorFor(hiResMode);
    phosphorAlive_ = true;
    for (int y = firstScanline; y < lastScanline; ++y) {
        if (state.hiRes) {
            buildBitStream(mem.data(), hgrRowAddress(y, videoHgrPage2(state)), stream,
                           state.dhgr ? uint8_t{0x7F} : uint8_t{0xFF}, hblDot(mem, state, y));
        } else if (sevenMLores(mem, state)) {
            sevenMLoresStream(mem, state, y, stream);
        } else {
            const uint16_t rowAddr = textRowAddress(y / 8, videoTextPage2(state));
            for (int x = 0; x < kWidth80; ++x) {
                const uint8_t byte = mem.data()[rowAddr + x / 14];
                const uint8_t nibble = (y & 4) ? byte >> 4 : byte & 0x0F;
                stream[x] = (nibble >> (x & 3)) & 1;
            }
        }
        uint8_t* hist = persistenceL80.data() + static_cast<size_t>(y) * kWidth80;
        uint32_t* out = frame80.data() + static_cast<size_t>(y) * kWidth80;
        for (int x = 0; x < kWidth80; ++x) {
            const int merged = std::max(stream[x] * 255, static_cast<int>(hist[x]));
            hist[x] = static_cast<uint8_t>(merged);
            const uint32_t r = (static_cast<uint32_t>(phos.r) * merged + 127) / 255;
            const uint32_t g = (static_cast<uint32_t>(phos.g) * merged + 127) / 255;
            const uint32_t b = (static_cast<uint32_t>(phos.b) * merged + 127) / 255;
            out[x] = 0xFF000000u | (b << 16) | (g << 8) | r;
        }
    }
}

// ─── IIe 80-column text ──────────────────────────────────────────────────
//
// On a IIe with 80COL on, the screen is 560 native horizontal pixels:
// 80 character cells × 7 px each. Aux RAM holds the EVEN columns (0,2,…)
// and main RAM holds the ODD columns (1,3,…). The display reads aux byte
// at the same logical address as the main byte — there's only one text
// page, just split across two banks. PAGE2 still selects between page 1
// and page 2 unless 80STORE is on (in which case writes to text page 1
// route to aux per the memory dispatcher; the display keeps reading from
// page 1 because only 80STORE+PAGE2 swaps banks at the memory layer, and
// the read here uses page 1 either way).
//
// The 4 KB IIe character ROM doubles as the alternate-character source:
// ALTCHAR=on reads the ROM's own $40-$7F slots, so flashing becomes
// mousetext + non-flashing inverse. When the user has not loaded a real
// charset ROM (`roms/apple2e_char.rom`), the built-in 5×7 fallback covers
// the printable range; ALTCHAR is then a no-op.

void Apple2Display::renderText80(Memory& mem, const Memory::DisplayState& state,
                                 int firstRow, int lastRow,
                                 int clipY0, int clipY1)
{
    const bool altCharSet = state.altChar;
    const uint8_t* main_ = mem.data();
    const uint8_t* aux_  = auxRam ? auxRam : mem.data();
    const bool flashPhase = flashPhase_;

    const bool useCharRom = mem.charRomActiveSize() >= 2048;
    const uint32_t litColor = textLitColor(hiResMode);

    for (int row = firstRow; row < lastRow; ++row) {
        // 80STORE + PAGE2 already routes writes to aux at the memory
        // layer, so reading from page 1 is the right thing for both halves.
        const uint16_t rowAddr = textRowAddress(row, videoTextPage2(state));
        for (int col = 0; col < 40; ++col) {
            // For each 40-byte text row, AUX byte renders the EVEN
            // 80-col cell (chars 0,2,4,…) at xCell0, MAIN byte the
            // ODD cell (chars 1,3,5,…) at xCell1.
            for (int half = 0; half < 2; ++half) {
                const uint8_t src   = (half == 0) ? aux_[rowAddr + col]
                                                  : main_[rowAddr + col];
                const int     cellX = col * 14 + half * 7;
                const int     cellY = row * 8;

                const auto rows = glyphRows7(src, mem.charRomBankData(state.an2), mem.charRomActiveSize(),
                                             useCharRom, altCharSet, flashPhase);
                for (int gy = 0; gy < 8; ++gy) {
                    const int y = cellY + gy;
                    if (y < clipY0 || y >= clipY1) continue;   // beam-split clip
                    for (int gx = 0; gx < 7; ++gx)
                        frame80[y * kWidth80 + (cellX + gx)] =
                            ((rows[gy] >> gx) & 1u) ? litColor : 0xFF000000u;
                }
            }
        }
    }
}

void Apple2Display::upscaleFrameToFrame80(int firstScanline, int lastScanline)
{
    // Pixel-double frame[] horizontally into frame80[] for the requested
    // scanline range. Each native 280-wide pixel becomes two 560-wide
    // pixels of identical colour. Used to bridge HGR (always rendered at
    // 280 wide) into the 560-wide frame80 buffer when mixed-mode 80-col
    // text is on at the bottom.
    for (int y = firstScanline; y < lastScanline; ++y) {
        const uint32_t* in  = frame.data()    + static_cast<size_t>(y) * kWidth;
        uint32_t*       out = frame80.data()  + static_cast<size_t>(y) * kWidth80;
        for (int x = 0; x < kWidth; ++x) {
            const uint32_t p = in[x];
            out[x * 2 + 0] = p;
            out[x * 2 + 1] = p;
        }
    }
}

// ─── IIe Double Hi-Res (DHGR) ────────────────────────────────────────────
//
// DHGR doubles HGR's horizontal resolution by interleaving aux RAM with
// main RAM at the byte level. Per scanline (HGR address formula already
// resolves the base of the row):
//
//   for c in 0..39:
//     aux_byte  = aux  [base + c]   → 7 dots at columns [c*14 .. c*14+6]
//     main_byte = main [base + c]   → 7 dots at columns [c*14+7 .. c*14+13]
//     bit 0 of each byte is the leftmost dot in its half.
//
// Total: 40 byte-pairs × 14 dots = 560 dots per scanline. [B] Apple
// IIe Technical Note #3 (text): "the most-significant bit of each byte is
// not used": the composite and mono paths read only bits 0..6. The RGB card's
// paths are the exception — its Mixed mode reads bit 7 as the mux select,
// and its 160 mode uses all eight bits (two codes a byte).
//
// Three color paths, picked by `hiResMode`:
//
//   ColorNTSC   — [D] composite artifact decode. 7-bit sliding window over
//                 the raw 560-dot stream, indexed into MAME's
//                 `kArtifactColorLut[128]`, then `rotl4b(value, absX+1)`
//                 selects the 4-bit lo-res palette index. Per-pixel
//                 (560 lookups/scanline) → produces the inter-cell
//                 fringing real composite Apple IIe monitors show. The
//                 `+1` matches MAME's `is_80_column = 1` for DHGR in
//                 `render_line_artifact_color` (apple2video.cpp:510-518, :941 @ mame0289).
//
//   ChatMauveRGB — the RGB card's own modes, by its latch and variant:
//                  BW560, COL140, Mixed, the Video-7's 160 mode and the
//                  Eve's (Apple2Display_ChatMauve.cpp). COL140, the one
//                  described here: each 4 consecutive dots form a nibble
//                  (bit 0 = leftmost), the nibble is rotated left by 1
//                  ([B] Apple IIe Technical Note #3, Table 2: see the
//                  COL140 branch below), and the result indexes the
//                  card's palette (`chatMauvePalette()`, the two tables
//                  of ChatMauvePalette.h), where indices 5 and 10 are
//                  *distinct* grays — the Le Chat Mauve trademark.
//
//   Mono*       — each dot = luminance bit × phosphor tint. No artifact
//                 decoding. Uses the dedicated `persistenceL80` history
//                 buffer (560×192), shared with HGR / GR, so the amber
//                 afterglow carries across modes.

void Apple2Display::renderDhgr(Memory& mem, const Memory::DisplayState& state,
                               int firstScanline, int lastScanline)
{
    const uint8_t* main_ = mem.data();
    const uint8_t* aux_  = auxRam ? auxRam : main_;

    const HiResMode m = hiResMode;
    const bool monochrome = (m == HiResMode::MonoWhite ||
                             m == HiResMode::MonoGreen ||
                             m == HiResMode::MonoAmber);
    // ChatMauveRGB without a plugged card silently falls back to NTSC
    // (matches a real IIe pulled out of its RGB adapter).
    const bool useChatMauve = (m == HiResMode::ChatMauveRGB) && (chatMauve != nullptr);
    const bool useComposite = !monochrome && !useChatMauve;
    const uint32_t* rgbCardPalette = useChatMauve
        ? chatMauvePalette() : kLoResPalette;

    // The card decides what DHGR means (LeChatMauveCard::dhgrMode: the
    // patent latch, the variant's fallbacks, the Eve's table IX-1). Three
    // of the Eve's answers are not decodes of the 560-dot stream at all.
    using DhgrMode = LeChatMauveCard::DhgrMode;
    // Inside a beam-raced replay the band carries the latch of its own
    // moment; a whole-frame render asks the card's current value.
    const DhgrMode dm = !useChatMauve ? DhgrMode::COL140
        : (bandLatch_ >= 0
               ? chatMauve->dhgrModeFor(
                     static_cast<LeChatMauveCard::RenderMode>(bandLatch_ & 0b11))
               : chatMauve->dhgrMode());
    if (useChatMauve) {
        if (dm == DhgrMode::CP280 && auxRam != nullptr) {
            renderHgrDuochrome(mem, state, firstScanline, lastScanline,
                               chatMauve->auxHiNibbleIsForeground());
            return;
        }
        if (dm == DhgrMode::COL280A || dm == DhgrMode::COL280B) {
            renderDhgrCol280(mem, state, firstScanline, lastScanline,
                             dm == DhgrMode::COL280B);
            return;
        }
        if (dm == DhgrMode::Blank) {
            // [B] Table IX-1 (Eve manual p. 118) «écran bloqué au noir»: HR1+HR2
            // without HR3; 001 and 101 come here too. CPREG keeps working underneath (Memory's aux
            // shadow), the picture is black.
            for (int y = firstScanline; y < lastScanline; ++y)
                std::fill_n(frame80.data() + static_cast<size_t>(y) * kWidth80,
                            kWidth80, 0xFF000000u);
            return;
        }
    }

    // Phosphor tint + decay. Mirrors the HGR mono path so DHGR mono now
    // shares the same amber afterglow / green persistence characteristics.
    const Phosphor phos = monochrome ? phosphorFor(m) : kPhosphorWhite;
    if (monochrome) phosphorAlive_ = true;
    const struct { uint8_t r, g, b; } tint = { phos.r, phos.g, phos.b };

    constexpr int kContextBits = 3;

    uint8_t  dots [kWidth80];   // raw 560-dot stream (mono + RGB-card paths)
    uint16_t pairs[40];         // aux+main packed words (composite path)
    const uint32_t* compPalette = compositePalette();

    for (int y = firstScanline; y < lastScanline; ++y) {
        const uint16_t rowAddr = hgrRowAddress(y, videoHgrPage2(state));
        uint32_t* outRow = frame80.data() + static_cast<size_t>(y) * kWidth80;

        if (useComposite) {
            // Composite color mode selection: NTSC = LUT row 0, Medium =
            // LUT row 1, 4Bit = square filter. [D] Matches MAME
            // `apple2video.cpp:545-563 @ mame0289` for DHGR.
            const int lutRow = (m == HiResMode::ColorCompMedium) ? 1 : 0;
            const bool squareFilter = (m == HiResMode::ColorComp4Bit);
            // Pack the aux+main pair as 14 bits: aux's bits 0..6 in the low
            // 7 (leftmost 7 dots of the cell pair), main's bits 0..6 in
            // bits 7..13 (rightmost 7 dots). Mirrors MAME's
            //   words[col] = (vaux & 0x7f) | ((vram & 0x7f) << 7);
            for (int c = 0; c < 40; ++c) {
                const uint8_t auxB  = aux_ [rowAddr + c] & 0x7Fu;
                const uint8_t mainB = main_[rowAddr + c] & 0x7Fu;
                pairs[c] = static_cast<uint16_t>(auxB | (mainB << 7));
            }

            // Incremental 7-bit window (3 left context + current + 3 right
            // context). At each step the lookup uses bits 0..6 of `w`,
            // then `w >>= 1` shifts the whole stream by one dot.
            uint32_t w = static_cast<uint32_t>(pairs[0]) << kContextBits;
            for (int col = 0; col < 40; ++col) {
                if (col + 1 < 40) {
                    w |= static_cast<uint32_t>(pairs[col + 1])
                         << (14 + kContextBits);
                }
                for (int b = 0; b < 14; ++b) {
                    const int absX = col * 14 + b;
                    unsigned loresIdx;
                    if (squareFilter) {
                        // Mode 2 (square) — literal MAME rotl4(w & 0x0f,
                        // x + is_80_column - 1) with is_80_column = 1 for DHGR,
                        // so the rotation is absX (= absX + 1 - 1). The nibble
                        // origin is (w >> kContextBits-1), one bit below the LUT
                        // window — same coupled correction as the HGR path.
                        // MAME-oracle bit-exact (0/2.2M dots).
                        const unsigned nibble = (w >> (kContextBits - 1)) & 0x0Fu;
                        loresIdx = rotl4b(
                            static_cast<uint8_t>(nibble | (nibble << 4)),
                            static_cast<unsigned>(absX));
                    } else {
                        const uint8_t lutEntry =
                            kArtifactColorLut[lutRow][w & 0x7Fu];
                        // is_80_column = 1 for DHGR → rotation = absX + 1.
                        loresIdx = rotl4b(
                            lutEntry, static_cast<unsigned>(absX + 1));
                    }
                    outRow[absX] = compPalette[loresIdx];
                    w >>= 1;
                }
            }
            continue;
        }

        // Build the 560-dot stream (mono + RGB-card both walk it).
        for (int c = 0; c < 40; ++c) {
            const uint8_t auxB  = aux_ [rowAddr + c];
            const uint8_t mainB = main_[rowAddr + c];
            const int base = c * 14;
            for (int i = 0; i < 7; ++i) {
                dots[base + i]     = static_cast<uint8_t>((auxB  >> i) & 1u);
                dots[base + 7 + i] = static_cast<uint8_t>((mainB >> i) & 1u);
            }
        }

        if (monochrome) {
            // Same max(target, history) rule as the HGR mono path
            // (renderMonoGraphics); decayPhosphor() has faded the history
            // for this frame already. MonoWhite has decay=0, so its history
            // is empty and the target is painted as is. MonoAmber's decay=0.96
            // [E] leaves about a third of the brightness after 25 frames.
            uint8_t* histRow = persistenceL80.data()
                             + static_cast<size_t>(y) * kWidth80;
            for (int x = 0; x < kWidth80; ++x) {
                const int target = dots[x] ? 255 : 0;
                const int merged = std::max(target, static_cast<int>(histRow[x]));
                histRow[x] = static_cast<uint8_t>(merged);
                const uint32_t r = (static_cast<uint32_t>(tint.r) * merged + 127) / 255;
                const uint32_t g = (static_cast<uint32_t>(tint.g) * merged + 127) / 255;
                const uint32_t b = (static_cast<uint32_t>(tint.b) * merged + 127) / 255;
                outRow[x] = (uint32_t(0xFF) << 24) | (b << 16) | (g << 8) | r;
            }
        } else {
            // Le Chat Mauve / Video-7 RGB card, on the 560-dot stream.
            constexpr uint32_t kWhite = 0xFFFFFFFFu;
            constexpr uint32_t kBlack = 0xFF000000u;

            if (dm == DhgrMode::Chunky160) {
                // Video-7 "160-wide" chunky mode: each video byte is two
                // 4-bit colour codes over its own seven dots, the full 560.
                // [B] US 4,631,692 (Video-7's patent), "THE 160x192 VIDEO
                //     MODE": the latch "samples the video bus ... and holds
                //     it for seven 14 MHz pixels"; the transfer to the RGB
                //     bus "must occur twice during the seven 14 MHz pixel
                //     duration. On the first transfer the RGB output BUS
                //     becomes BUS1 and on the second transfer it becomes BUS2
                //     (note that the reverse order may also be selected).
                //     Since 80 such periods exist in a horizontal line ... a
                //     total of 160 different four bit codes".
                // [D] MAME `dhgr_update` @ e1479b7a, rgbmode==2 (:906-930),
                //     which POM2 followed until 2026-12-04, gives each code
                //     three dots — 480 wide between two 40-dot black margins
                //     (its own comment: the aspect ratio "won't be perfect").
                //     The patent wins: no margin, seven dots a byte. [D] AppleWin
                //     RGBMonitor.cpp @ 7fd7fd7c also fills the 560.
                // [B] Aux byte first, codes not rotated: Video-7 64K RGB
                //     Interface Manual § 7.6.3 p. 39.
                // [A] Low nibble first: D. C. Johnson, owner, AAL 1986-08;
                //     [C] Video-7's own plot driver and the AppleColor demo's ($A182-$A202).
                // [F] The 4 + 3 split (no half dot). [D] AppleWin `UpdateDHiRes160Cell`
                //     (RGBMonitor.cpp:963-989 @ 7fd7fd7c): the same, two
                //     dots further right. Settled by: a Video-7 capture.
                // Video-7 variant only; the Chat Mauve boards fold this latch
                // value into COL140 ([B] Manuel Arlequin: 140 / 560 / mixed).
                int x = 0;
                for (int c = 0; c < 40; ++c) {
                    const unsigned bytes[2] = { aux_[rowAddr + c], main_[rowAddr + c] };
                    for (unsigned v : bytes) {
                        const uint32_t first  = rgbCardPalette[v & 0x0Fu];
                        const uint32_t second = rgbCardPalette[(v >> 4) & 0x0Fu];
                        for (int i = 0; i < 4; ++i) outRow[x++] = first;
                        for (int i = 0; i < 3; ++i) outRow[x++] = second;
                    }
                }
            } else if (dm == DhgrMode::BW560) {
                // 560 dots black and white — the clean version of what a
                // mono monitor shows ([D] MAME rgbmode 0 forces the mono
                // renderer, `dhgr_update` @ e1479b7a :896,941-944).
                for (int x = 0; x < kWidth80; ++x)
                    outRow[x] = dots[x] ? kWhite : kBlack;
            } else if (dm == DhgrMode::COL140) {
                // [B] The patent's 140×192 mode: each 4-dot cell of the
                // line's fixed grid is one colour, the nibble (bit 0 =
                // leftmost dot) rotated LEFT by one into lo-res numbering
                // ([B] Apple IIe Technical Note #3, Table 2 (text), all 16
                // rows: the composite numbering, not a card's; [B] Video-7 manual § 7.6.2 p. 38 (page image),
                // "rotated right one bit"; [B] the Eve's own PLA, T30-T33; [D] AppleWin `UpdateDHiResCellRGB` @
                // 7fd7fd7c, MAME @ e1479b7a :975). No fringing.
                for (int cell = 0; cell < kWidth80 / 4; ++cell) {
                    const int d = cell * 4;
                    const unsigned nib = dots[d] | (dots[d + 1] << 1)
                                       | (dots[d + 2] << 2) | (dots[d + 3] << 3);
                    const uint32_t col = rgbCardPalette[((nib << 1) | (nib >> 3)) & 0x0Fu];
                    outRow[d] = outRow[d + 1] = outRow[d + 2] = outRow[d + 3] = col;
                }
            } else {
                // Mixed COL140 + BW560 — docs/chatmauve_plan.md § 3.3. The
                // hardware is a per-BYTE mux (the byte's bit 7 selects the
                // 560 path or the 140 path for its seven dots — [B] US
                // 4,631,692, the MIX mux) over the 140 path's 4-dot cell
                // latch, which runs free on the line's grid whatever the
                // mux does. The two
                // boundary rules — [A] fenarinarsa, observed on his own //c
                // adapter (AppleWin PR #837 text, 2020-09-24; code [D]
                // `UpdateDHiResCellRGB` @ 98b72658) — fall out of it (the
                // CUT; the patent's FIG. 2 text does not produce the REPEAT
                // [F]; MAME @ e1479b7a paints the straddling cell instead [D]):
                //   * a colour cell that runs into a BW byte is CUT there
                //     (the mux switched; the BW byte paints its own bits);
                //   * a BW byte that runs into a colour byte has its LAST
                //     BW dot repeated until the next cell boundary (the
                //     latch was not reloaded at a cell start, so the 140
                //     path is still holding the level the 560 path left).
                // The cell's colour is the nibble of the raw stream on the
                // grid, wherever its four bits come from — as AppleWin.
                // [B] The Manuel Arlequin's (as quoted by Extasie Chat
                // Mauve Reloaded) "il est fortement conseillé que les 4 bits
                // 7 des octets d'une cellule soient dans un même état" is
                // advice to stay clear of exactly these two cases.
                // [D] MAME's byte-level rule @ e1479b7a (colour dots of a
                // partial cell painted from the mixed nibble) is the
                // approximation this replaces. Dragon Wars encodes bit 7
                // the other way round — and [A] on real //c adapters its
                // title shows in B&W (nicolho, AppleWin #631; fenarinarsa,
                // #764): `invertBit7` is [D] AppleWin's compatibility
                // switch (`-rgb-card-invert-bit7` @ 7fd7fd7c), not the
                // hardware's behaviour.
                const uint8_t bit7Xor = chatMauve->invertBit7() ? uint8_t{0x80} : uint8_t{0};
                bool    lastColor = true;   // stream start: no partial cell to repeat into
                uint8_t lastBit   = 0;
                for (int b = 0; b < 80; ++b) {
                    const uint8_t byte = ((b & 1) ? main_[rowAddr + (b >> 1)]
                                                  : aux_ [rowAddr + (b >> 1)]) ^ bit7Xor;
                    const bool isColor = (byte & 0x80u) != 0;
                    const int  d0 = b * 7;
                    // First dot of this byte that starts a fresh cell.
                    const int  firstFullCell = (d0 + 3) & ~3;
                    for (int d = d0; d < d0 + 7; ++d) {
                        if (isColor) {
                            if (!lastColor && d < firstFullCell) {
                                outRow[d] = lastBit ? kWhite : kBlack;   // repeat rule
                            } else {
                                const int c = d & ~3;
                                const unsigned nib = dots[c] | (dots[c + 1] << 1)
                                                   | (dots[c + 2] << 2) | (dots[c + 3] << 3);
                                outRow[d] = rgbCardPalette[((nib << 1) | (nib >> 3)) & 0x0Fu];
                            }
                        } else {
                            lastBit   = dots[d];
                            outRow[d] = lastBit ? kWhite : kBlack;
                        }
                    }
                    lastColor = isColor;
                }
            }
        }
    }
}

// ─── Composite-signal generator for the OpenEmulator shader path ─────────
//
// Produces a 14.318 MHz 1-bit luminance waveform (560 samples × 192 lines)
// that the OpenEmulator demod (NtscPostProcessor's shader, its CPU twin) decodes as Y/U/V. Each
// scanline of the Apple II video output is exactly 560 samples wide at
// the 4×-subcarrier rate — the same width DHGR already uses natively —
// so HGR (with its half-dot delay), DHGR, and text all naturally fit.
//
// The signal is generated for every mode: HGR, DHGR, 40/80-column text,
// lo-res GR (paintLoRes40) and DLGR (paintLoResDouble, aux+main).
bool Apple2Display::fillCompositeSignal(Memory& mem,
                                        const std::vector<Memory::VideoEvent>& events)
{
    // Beam-racing: when the frame logged mid-scanline display soft-switch
    // edges we recompose the signal band-by-band, starting from the
    // frame-start state and applying each event at its scanline boundary —
    // mirroring renderBeamRacing()'s replay, but writing the 14.318 MHz
    // waveform instead of the RGBA framebuffer. `state` is mutable so the
    // paint helpers (capturing it by reference) see the per-band switches.
    // Same rule as render()'s own `state` (see there): the frame-start
    // snapshot describes the PUBLISHED frame, and the live one has already
    // moved into the recording frame — an event-free frame is not an excuse
    // to paint the signal from a state that belongs to the next one. Only
    // before the machine's first video frame (frameCounter 0 — no publication
    // has happened, and the display tests drive Memory with no clock at all)
    // is the live state the better description.
    const bool beamRace = !events.empty();
    Memory::DisplayState state = (beamRace || frameCounter > 0)
                                     ? mem.getDisplayStateAtFrameStart()
                                     : mem.getDisplayState();
    // Switches poked while the machine is stopped never reach the published
    // snapshot — same rule (and the same helper) as render()'s routing state.
    applyIdleSwitchOverride(state, mem);
    signalPhaseOffset_ = 0;
    signalPhaseRow_.fill(0);
    // Zero first so bands a given mode leaves unpainted (mixed-mode text band,
    // a text→graphics split's empty rows) read as black instead of stale.
    std::fill(signalBuf.begin(), signalBuf.end(), 0);
    const uint8_t* ram = mem.data();
    const uint8_t* aux = auxRam ? auxRam : ram;
    const bool flashPhase = flashPhase_;
    const bool  useCharRom = mem.charRomActiveSize() >= 2048;
    // NOTE: ALTCHAR is read as `state.altChar` inside each paint helper, not
    // hoisted here — `state` is reassigned per beam-race segment below, so a
    // mid-frame $C00E/$C00F flip must reach the glyph lookup (the RGBA path
    // already passes per-band state.altChar through renderText/renderText80).

    // Helper: paint one text row (40 cols × 8 scanlines = 7×8 dots per cell,
    // each dot doubled to 2 signal samples → 14 samples per cell, 560/line).
    // clipY0/clipY1 bound the written scanlines for non-row-aligned beam
    // splits (bandRows hands a straddled row to both bands — see bandRows).
    auto paintText40 = [&](int firstRow, int lastRow, int col0, int col1,
                           int clipY0, int clipY1) {
        for (int row = firstRow; row < lastRow; ++row) {
            const uint16_t rowAddr = textRowAddress(row, videoTextPage2(state));
            for (int col = col0; col < col1; ++col) {
                const uint8_t src = ram[rowAddr + col];
                const auto bytes = glyphRows7(src, mem.charRomBankData(state.an2), mem.charRomActiveSize(),
                                              useCharRom, state.altChar, flashPhase);
                for (int gy = 0; gy < 8; ++gy) {
                    const int y = row * 8 + gy;
                    if (y < clipY0 || y >= clipY1) continue;
                    uint8_t* dst = signalBuf.data()
                                 + static_cast<size_t>(y) * kSignalWidth
                                 + col * 14;
                    for (int gx = 0; gx < 7; ++gx) {
                        const uint8_t lit = ((bytes[gy] >> gx) & 1u) ? 0xFFu : 0x00u;
                        dst[gx * 2 + 0] = lit;
                        dst[gx * 2 + 1] = lit;
                    }
                }
            }
        }
    };

    // Helper: paint one 80-col text row (80 cols × 8 dots × 7 pixels = 560).
    // col0/col1 are byte columns (0..40); each maps to two 80-col cells.
    auto paintText80 = [&](int firstRow, int lastRow, int col0, int col1,
                           int clipY0, int clipY1) {
        for (int row = firstRow; row < lastRow; ++row) {
            const uint16_t rowAddr = textRowAddress(row, videoTextPage2(state));
            for (int col = col0 * 2; col < col1 * 2; ++col) {
                // Aux RAM holds even columns, main RAM odd columns
                // (AppleWin scanner convention).
                const uint8_t src = (col & 1) ? ram[rowAddr + (col >> 1)]
                                              : aux[rowAddr + (col >> 1)];
                const auto bytes = glyphRows7(src, mem.charRomBankData(state.an2), mem.charRomActiveSize(),
                                              useCharRom, state.altChar, flashPhase);
                for (int gy = 0; gy < 8; ++gy) {
                    const int y = row * 8 + gy;
                    if (y < clipY0 || y >= clipY1) continue;
                    uint8_t* dst = signalBuf.data()
                                 + static_cast<size_t>(y) * kSignalWidth
                                 + col * 7;
                    for (int gx = 0; gx < 7; ++gx) {
                        dst[gx] = ((bytes[gy] >> gx) & 1u) ? 0xFFu : 0x00u;
                    }
                }
            }
        }
    };

    // Helper: paint a band of HGR scanlines [first, last) at 280 dots ×
    // 2 = 560 signal samples per line. Uses the existing 560-sub-pixel
    // bit stream builder (which already applies the per-byte half-dot
    // delay from bit 7).
    auto paintHgr = [&](int first, int last, int col0, int col1) {
        // AN3 low suppresses the half-dot delay in plain HGR, as in renderHiRes ([B] there).
        const uint8_t bit7Mask = state.dhgr ? uint8_t{0x7F} : uint8_t{0xFF};
        uint8_t stream[kStreamLen];
        // Each byte column is 14 signal samples (40 × 14 = 560). The stream is
        // built for the WHOLE scanline (so the half-dot delay / byte-boundary
        // fringing keeps its neighbour context) and only [col0,col1) written.
        const int s0 = col0 * 14;
        const int s1 = col1 * 14;
        for (int y = first; y < last; ++y) {
            const uint16_t rowAddr = hgrRowAddress(y, videoHgrPage2(state));
            buildBitStream(ram, rowAddr, stream, bit7Mask, hblDot(mem, state, y));
            uint8_t* dst = signalBuf.data()
                         + static_cast<size_t>(y) * kSignalWidth;
            // A delayed byte starts with the last dot actually sent,
            // even if another page or LORES supplied that dot.
            if (s0 && (ram[rowAddr + col0] & bit7Mask & 0x80))
                stream[s0] = dst[s0 - 1] != 0;
            for (int x = s0; x < s1; ++x) {
                dst[x] = stream[x] ? 0xFFu : 0x00u;
            }
        }
    };

    // Helper: paint a band of DHGR scanlines [first, last). DHGR
    // interleaves aux+main HGR memory at 7 bits each — 14 dots per byte
    // pair, 40 byte pairs per line = 560 dots = 560 signal samples.
    auto paintDhgr = [&](int first, int last, int col0, int col1) {
        for (int y = first; y < last; ++y) {
            const uint16_t rowAddr = hgrRowAddress(y, videoHgrPage2(state));
            uint8_t* dst = signalBuf.data()
                         + static_cast<size_t>(y) * kSignalWidth;
            for (int c = col0; c < col1; ++c) {
                const uint8_t auxB  = aux[rowAddr + c] & 0x7Fu;
                const uint8_t mainB = ram[rowAddr + c] & 0x7Fu;
                const int base = c * 14;
                for (int i = 0; i < 7; ++i) {
                    dst[base + i    ] = ((auxB  >> i) & 1u) ? 0xFFu : 0x00u;
                    dst[base + 7 + i] = ((mainB >> i) & 1u) ? 0xFFu : 0x00u;
                }
            }
        }
    };

    // Helper: paint a band of lo-res block-rows [first, last). Each
    // block-row is 4 signal scanlines of one half (low nibble = upper,
    // high nibble = lower) of one 40-byte text-row. A real Apple II in
    // lo-res emits the 4-bit colour nibble as a repeating bit pattern at
    // the 4×-subcarrier rate — exactly one of the 16 NTSC artifact
    // patterns. We just emit `(nibble >> (x mod 4)) & 1` at every
    // sample; the demodulator then recovers the colour
    // from the pattern's spectral content, same path HGR uses.
    auto paintLoRes40 = [&](int firstBlockRow, int lastBlockRow, int col0, int col1,
                            int clipY0, int clipY1) {
        for (int blockRow = firstBlockRow; blockRow < lastBlockRow; ++blockRow) {
            const int textRow = blockRow / 2;
            const bool upperHalf = (blockRow % 2 == 0);
            const uint16_t rowAddr = textRowAddress(textRow, videoTextPage2(state));
            for (int col = col0; col < col1; ++col) {
                const uint8_t b = ram[rowAddr + col];
                const uint8_t nibble = upperHalf
                    ? static_cast<uint8_t>(b & 0x0Fu)
                    : static_cast<uint8_t>((b >> 4) & 0x0Fu);
                for (int dy = 0; dy < 4; ++dy) {
                    const int y = blockRow * 4 + dy;
                    if (y < clipY0 || y >= clipY1) continue;
                    uint8_t* dst = signalBuf.data()
                                 + static_cast<size_t>(y) * kSignalWidth
                                 + col * 14;
                    for (int dx = 0; dx < 14; ++dx) {
                        const int absX = col * 14 + dx;
                        const uint8_t bit = (nibble >> (absX & 3)) & 1u;
                        dst[dx] = bit ? 0xFFu : 0x00u;
                    }
                }
            }
        }
    };

    // DLGR: aux nibble on the even 7-dot half, main on the odd — MAME
    // lores_update<Double>; mirrors renderLoResDouble(). NOT the rotl4'd
    // aux nibble: that rotation is the COLOUR the raw stream demodulates
    // to (MAME's square filter maps aNib[absX&3] onto rotl4(aNib,1)), so
    // pre-rotating the bit stream applied it twice.
    auto paintLoResDouble = [&](int firstBlockRow, int lastBlockRow, int col0, int col1,
                                int clipY0, int clipY1) {
        for (int blockRow = firstBlockRow; blockRow < lastBlockRow; ++blockRow) {
            const int  textRow   = blockRow / 2;
            const bool upperHalf = (blockRow % 2 == 0);
            const uint16_t rowAddr = textRowAddress(textRow, videoTextPage2(state));
            for (int col = col0; col < col1; ++col) {
                const uint8_t mb = ram[rowAddr + col];
                const uint8_t ab = aux[rowAddr + col];
                const uint8_t mNib = upperHalf
                    ? static_cast<uint8_t>(mb & 0x0Fu)
                    : static_cast<uint8_t>((mb >> 4) & 0x0Fu);
                const uint8_t aNib = upperHalf
                    ? static_cast<uint8_t>(ab & 0x0Fu)
                    : static_cast<uint8_t>((ab >> 4) & 0x0Fu);
                for (int dy = 0; dy < 4; ++dy) {
                    const int y = blockRow * 4 + dy;
                    if (y < clipY0 || y >= clipY1) continue;
                    uint8_t* dst = signalBuf.data()
                                 + static_cast<size_t>(y) * kSignalWidth
                                 + col * 14;
                    // The nibble pattern is emitted at the ABSOLUTE
                    // 14.318 MHz sample index (col*14+dx), same as
                    // paintLoRes40's `(nibble >> (absX & 3))` — the real
                    // hardware's pattern generator is locked to the colour
                    // subcarrier, not restarted per 7-dot half-cell.
                    // Indexing by `dx & 3` rotated the hue by (2·col) mod 4
                    // per column (14 ≡ 2 mod 4), making a uniform DLGR fill
                    // demodulate to alternating colours.
                    // Aux runs at the absolute phase, main one sample later
                    // (MAME's 0x0880 / 0x2220 main mask starts the nibble at
                    // dot 7 of the cell, i.e. absolute phase 3).
                    for (int dx = 0; dx < 7; ++dx) {
                        const uint8_t bit = (aNib >> ((col * 14 + dx) & 3)) & 1u;
                        dst[dx] = bit ? 0xFFu : 0x00u;
                    }
                    for (int dx = 0; dx < 7; ++dx) {
                        const uint8_t bit =
                            (mNib >> ((col * 14 + 7 + dx + 1) & 3)) & 1u;
                        dst[7 + dx] = bit ? 0xFFu : 0x00u;
                    }
                }
            }
        }
    };

    // Paint one band × column segment [scanY0, scanY1) × byte columns
    // [col0, col1) according to the CURRENT `state` (set per segment by the
    // beam-race replay below). Mirrors renderInternalBand()'s decision tree —
    // same bandRows/bandScanlines clipping — but writes into signalBuf instead
    // of frame / frame80. Every painter (280-wide AND the 560-wide IIe modes)
    // honours [col0, col1) — the signal builders are simple per-column bit
    // emitters (no NTSC artifact window: the shader demodulates downstream), so
    // the horizontal mid-scanline split lands in the OE/AppleWin demod picture
    // too, not just the RGBA framebuffer.
    // The MIXED band. Where its text is coloured (mixedTextDots_: the NTSC
    // rules and the MIXED text choice, Apple2Display_Burst.cpp — the burst is
    // on during MIXED text, [B] Sather IIe p. 8-16) its dots go INTO the
    // signal: demodulated by the signal pipelines, decoded through their own
    // table by the LUT ones (colourMixedBandFromTable). Otherwise the band
    // stays black here and crisp text is composited after demod
    // (patchMixedTextBand); a PAL //e's latch cuts that text's chroma.
    auto mixedBand = [&](int scanY0, int scanY1, int col0, int col1) {
        if (!mixedTextDots_ && !awBandDots_) { mixedBandLeftBlack_ = true; return; }
        const int y0 = std::max(scanY0, kMixedTextFirstScanline);
        const bool t80 = mem.isIIE() && state.eightyCol;
        int lo = 0, hi = 0;
        setSignalPhase(t80 ? 1 : 0, y0, scanY1);
        if (bandRows(y0, scanY1, 20, 24, &lo, &hi)) {
            if (t80) paintText80(lo, hi, col0, col1, y0, scanY1);
            else     paintText40(lo, hi, col0, col1, y0, scanY1);
        }
    };
    auto paintSignalBand = [&](int scanY0, int scanY1, int col0, int col1) {
        int lo = 0, hi = 0;
        if (state.textMode) {
            setSignalPhase((mem.isIIE() && state.eightyCol) ? 1 : 0, scanY0, scanY1);  // [D] MAME apple2video.cpp:764 @ mame0289, is_80_column
            if (bandRows(scanY0, scanY1, 0, 24, &lo, &hi)) {
                if (signalPhaseOffset_) paintText80(lo, hi, col0, col1, scanY0, scanY1);
                else
                    paintText40(lo, hi, col0, col1, scanY0, scanY1);
            }
            return;
        }
        if (!state.hiRes) {
            // Lo-res / DLGR: each block-row is 4 signal scanlines. Block
            // rows are rounded outward and the painters clip to [lo, hi),
            // so a block straddling a beam split is painted by both bands,
            // each within its own scanlines (same policy as bandRows).
            const bool isDlgr   = mem.isIIE() && state.eightyCol && state.dhgr;
            // [D] MAME's `is_80_column` term is Double for lores_update, exactly
            // as it is `true` for dhgr_update — the demod's colour reference
            // advances one 14.318 MHz sample in every 80-column mode
            // (apple2video.cpp:738 @ mame0289 `render_line(..., monochrome, Double)`).
            // It used to be left at 0 here, which cancelled the pre-rotated
            // aux nibble paintLoResDouble emitted and hid both errors; with
            // the stream corrected to MAME's, the term has to be real.
            setSignalPhase(isDlgr ? 1 : 0, scanY0, scanY1);
            const int  blockEnd = state.mixedMode ? 40 : 48;  // block-rows
            if (bandScanlines(scanY0, scanY1, 0, blockEnd * 4, &lo, &hi)) {
                const int brLo = lo / 4;
                const int brHi = (hi + 3) / 4;
                if (isDlgr) paintLoResDouble(brLo, brHi, col0, col1, lo, hi);
                else if (sevenMLores(mem, state)) {
                    uint8_t stream[kStreamLen];
                    for (int y = lo; y < hi; ++y) {
                        sevenMLoresStream(mem, state, y, stream);
                        uint8_t* dst = signalBuf.data() + static_cast<size_t>(y) * kSignalWidth;
                        for (int x = col0 * 14; x < col1 * 14; ++x) dst[x] = stream[x] ? 0xFFu : 0x00u;
                    }
                } else      paintLoRes40(brLo, brHi, col0, col1, lo, hi);
            }
            // Mixed-mode text band stays black — crisp mono text is composited
            // after demod (patchMixedTextBand), same as HGR mixed. Say so, so
            // render() can gate the patch on the rows actually blanked rather
            // than on the frame's final soft-switch state.
            if (state.mixedMode && scanY1 > kMixedTextFirstScanline)
                mixedBand(scanY0, scanY1, col0, col1);
            return;
        }
        // Hi-res — DHGR variant when on IIe with 80COL + DHIRES, else HGR.
        // The phase is recorded per scanline (setSignalPhase); a mid-frame
        // HGR↔DHGR split demodulates each band with its own (DISPLAY-004).
        const bool isDhgr = mem.isIIE() && state.eightyCol && state.dhgr && state.hiRes;
        setSignalPhase(isDhgr ? 1 : 0, scanY0, scanY1);
        const int hiResEnd = state.mixedMode ? 160 : 192;
        if (bandScanlines(scanY0, scanY1, 0, hiResEnd, &lo, &hi)) {
            if (isDhgr) paintDhgr(lo, hi, col0, col1); else paintHgr(lo, hi, col0, col1);
        }
        // Mixed-mode text band: see lo-res note above (mixedBand).
        if (state.mixedMode && scanY1 > kMixedTextFirstScanline)
            mixedBand(scanY0, scanY1, col0, col1);
    };

    if (!beamRace) {                 // full frame, in beam-time RAM bands
        int y0 = 0;
        for (const uint16_t cut : beamCuts_) {
            if (bandHook_) bandHook_(y0);
            paintSignalBand(y0, cut, 0, 40);
            y0 = cut;
        }
        if (bandHook_) bandHook_(y0);
        paintSignalBand(y0, kSignalHeight, 0, 40);
        signalPhaseUniform_ = std::all_of(signalPhaseRow_.begin(), signalPhaseRow_.end(),
            [&](std::uint8_t p) { return p == signalPhaseRow_[0]; });
        return true;
    }

    // Beam-racing: replay the event log through the SAME band × column-segment
    // decomposition the RGBA path uses (forEachBeamSegment), painting each
    // segment into signalBuf. `state` is the mutable local the paint helpers
    // capture by reference, so set it per segment before painting.
    Memory::DisplayState beamStart = mem.getDisplayStateAtFrameStart();
    applyIdleSwitchOverride(beamStart, mem);
    Memory::DisplayState left{};
    forEachBeamSegment(beamStart, events,
        mem.videoStandard(), 0b11,
        [&](const Memory::DisplayState& st, int y0, int y1, int col0, int col1,
            uint8_t) {
            state = st;
            paintSignalBand(y0, y1, col0, col1);
            signalInFlightColumn(mem, left, st, col0, y0, y1);   // Apple2Display_Beam.cpp
            left = st;
        }, bandHook());
    signalPhaseUniform_ = std::all_of(signalPhaseRow_.begin(), signalPhaseRow_.end(),
        [&](std::uint8_t p) { return p == signalPhaseRow_[0]; });
    return true;
}

// The lit colour of the monitor, for a card's own picture (Apple2Display.h).
uint32_t Apple2Display::monitorLitColor() const { return textLitColor(hiResMode); }

// The phosphor's fade, once per render() over the WHOLE history, before any
// painter runs; the painters only merge, max(target, history). Until
// 2026-12-23 each graphics painter faded the rows it painted, so rows showing
// text or a card's picture, or a hidden window, kept theirs, and the old
// picture came back at 85-96 % when graphics returned.
// The fade follows EMULATED frames, not render() calls: a paused machine, or a
// 120 Hz monitor, repaints the same frame with no fade. Two cases clear it:
// no persistence (MonoWhite: an erased dot must go out even with the clock
// stopped, as on the paint editor's canvas), and a clock that went BACK (a
// rewind, a session load), also inside one frame. A load that lands LATER in
// the very same frame cannot be told from time passing: the old picture then
// fades from the next frame on, as any afterglow.
void Apple2Display::decayPhosphor(uint64_t emuFrame, uint64_t cycle)
{
    const uint64_t last = lastEmuFrame_;
    lastEmuFrame_ = emuFrame;
    if (!phosphorAlive_) return;
    float k = phosphorFor(hiResMode).decay;
    if (emuFrame < last || cycle < lastRenderCycle_) k = 0.0f;
    if (k > 0.0f && emuFrame == last) return;
    if (k > 0.0f && emuFrame - last > 1) k = std::pow(k, static_cast<float>(emuFrame - last));
    unsigned any = 0;
    for (uint8_t& b : persistenceL80) {
        b = static_cast<uint8_t>(static_cast<float>(b) * k);
        any |= b;
    }
    phosphorAlive_ = any != 0;
}
