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

using namespace pom2::a2v;      // Apple2VideoDecode.h: bit doubler, artifact LUT, rotl4b, stream builders, avgRgb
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
        // Remember the user's mode only the FIRST time, or a second //c-PAL
        // visit would overwrite it with ChatMauveRGB and strand them there.
        if (current == HiResMode::ChatMauveRGB)
            return { HiResMode::ChatMauveRGB, hasRemembered, remembered };
        return { HiResMode::ChatMauveRGB, true, current };
    }
    // Restore only what WE forced; an RGB mode the user picked has nothing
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
    // No afterglow of the old mode in the new one.
    std::fill(persistenceL80.begin(), persistenceL80.end(), 0);
    phosphorAlive_ = false;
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
    // Interleaved because the row counter also refreshes the dynamic RAM.
    // See docs/dev/memory-bus.md § Text/HGR row interleave.
    const uint16_t base = page2 ? 0x0800 : 0x0400;
    return static_cast<uint16_t>(base + 0x80 * (y & 7) + 0x28 * (y >> 3));
}

uint16_t Apple2Display::hgrRowAddress(int y, bool page2)
{
    // [C] Applesoft HPOSN ($F411) returns these bases in $26/$27 on both hi-res pages.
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
    // MIXED counts as graphics: its graphics painter writes phosphor persistence.
    // Leaving the candidate key invalid bars the next frame from skipping:
    // render() commits whatever this function leaves behind.
    if (!state.textMode || state.mixedMode) return false;

    // $0400-$0BFF = text pages 1 AND 2, from BOTH main and aux: the union, so
    // no page/80STORE/80COL routing rule can be got wrong. Over-covering costs
    // a bigger memcmp; under-covering would show a stale screen.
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
    // The char ROM goes in by VALUE too: reloading another set can reuse the
    // same heap block, so pointer+size alone could miss a glyph change. It is
    // the ACTIVE 4 KB set (an 8 KB dual-bank ROM's half chosen by AN2); the
    // pointer differs between banks, so an AN2 font switch invalidates the key.
    const uint8_t* cromData = mem.charRomBankData(state.an2);
    const std::size_t cromSize = mem.charRomActiveSize();
    k.charRom     = cromData;
    k.charRomSize = cromSize;
    // Le Chat Mauve state the guest moves with no DisplayState change and no
    // video event ($C0B0-$C0BF: TextFrameKey in the header). The $C05E/$C05F
    // latch does emit events; keying on it too removes that dependence.
    k.chatMauve = chatMauve;
    k.chatMauveState =
        chatMauve ? static_cast<int>(chatMauve->renderStateKey()) : -1;
    // A VidHD's $C022 write moves neither video RAM nor a soft switch: key on
    // the text colours, line by line (the card follows $C022 along the beam).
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
    // `state` is the PUBLISHED frame's, never `mem.getDisplayState()`: the
    // frame-skip key is built from the published one and the two must agree.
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
    // Every single-HGR state under the card; the card decides (hgrMode), this
    // only routes. AN3 on: ordinary HGR. AN3 off with 80COL off:
    //   Féline: monochrome ([B] Féline manual p. 38, `POKE -16290,0`).
    //   Video-7: foreground/background ([B] at LeChatMauveCard::hgrMode; [D] MAME
    //     `hgr_update` @ e1479b7a: rgb_monitor && m_dhires && !m_80col).
    //   Eve: keeps decoding but for HR 110 and 111 ([F] settled by: an Eve owner).
    // AN3 off WITH 80COL on is DHGR: the IIe path below, renderDhgr asks dhgrMode.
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
    // renderBeamRacing's paint): double this 280-wide band into frame80, the
    // buffer of the card's 560-wide segments (DIX mixes TEXT/GR bands with
    // Féline HGR in one frame). Static frames keep the native 280 render.
    if ((cm && bandLatch_ >= 0) || force560_) {
        upscaleFrameToFrame80(scanY0, scanY1);
        setUseFrame80(true);
    }
}

Apple2Display::RasterPos Apple2Display::frameCycleToPos(uint64_t emuCycle,
                                                       VideoStandard std)
{
    // The inverse of Memory::pushVideoEventLocked's scanline derivation.
    // PAL = 312 lines/frame, NTSC = 262; the 65-cycle line is the same.
    const VideoTiming& t = pom2VideoTiming(std);
    const uint64_t kCyclesPerScanline = static_cast<uint64_t>(t.cyclesPerScanline);
    const uint64_t kScanlinesPerFrame = static_cast<uint64_t>(t.scanlinesPerFrame);
    const uint64_t rawLine = (emuCycle / kCyclesPerScanline) % kScanlinesPerFrame;
    // VBL lines collapse to kHeight (192), the recorder's own "not visible"
    // stamp; clamping to 191 would make a spurious split on the last line.
    // The visible replay consumes only byteCol from this function.
    const int scanline = rawLine < static_cast<uint64_t>(kHeight)
                             ? static_cast<int>(rawLine)
                             : kHeight;
    // The 40-byte window opens at hpos 25, after HBL. A switch thrown in HBL
    // lands at byteCol 0 and governs the whole line.
    const int hpos    = static_cast<int>(emuCycle % kCyclesPerScanline);
    // -24, not -25: an access AT hpos 25+c is too late for column c. The
    // scanner latches that byte during phi1 of the cycle whose phi2 the CPU
    // uses, so the switch first shows at column c+1.
    // [A] French Touch's MAD EFFECT, code tuned on the iron (ruling of
    // 2026-11-08, CLAUDE.md), read by REPLAY in POM2, not by a capture on
    // hardware (GPLv3 sources in disks_5.4/demo/madef/): over all 65 candidate
    // phases, its 192 per-scanline lit-run starts ($C055, the silhouette's
    // edge) ALL land inside the 40 columns only for offsets 21..24 (at 25 the
    // leftmost ones spill one cycle into HBL and clamp to column 0); 24, the
    // edge of that band, is the one with a mechanism behind it. Sweep the
    // OPENING switch alone: the `$C054` that closes the run is legitimately
    // thrown in HBL.
    // Per-switch columns: beamColForEvent (Apple2Display_Beam.cpp).
    const int byteCol = std::clamp(hpos - kVideoAccessColumnOffset, 0, 40);
    return {scanline, byteCol};
}

void Apple2Display::patchMixedTextBand(Memory& mem,
                                       const Memory::DisplayState& state,
                                       const std::vector<Memory::VideoEvent>& events)
{
    // `state` is the PUBLISHED frame's, from render(). The live
    // `mem.getDisplayState()` is the recording frame's: a flip made after the
    // published frame closed would skip the band or draw the wrong page.
    //
    // A switch thrown INSIDE the band is replayed per segment, in the 560
    // domain of frame80, or a per-line page split in rows 160-191 would show
    // one page only. Test the split FIRST: a frame that leaves mixed mode
    // inside the band ends non-mixed, and its blanked rows
    // (`mixedBandLeftBlack_`) still need painting.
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

    // The band's PAGE follows the rule that chose the graphics rows' page above
    // it (forEachBeamSegment's one-way page flip, Apple2Display_Beam.cpp): with
    // no beam-time RAM, PAGE2 throws that all go one way show the final page on
    // the whole picture, and a throw made in VBL counts, which `state` leaves
    // out. It matters on the frames the write log does not cover: the first with
    // events after a quiet stretch, after a rewind or a snapshot load (DISPLAY-016).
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
    // path, early returns included. See Apple2Display.h (textFrameKey_).
    struct KeyPublisher {
        Apple2Display* self;
        ~KeyPublisher() { self->commitTextFrameKey(); }
    } keyPublisher{this};
    cardBorder_.store(!isMonochrome() ? cardBorderNow() : 0,
                      std::memory_order_relaxed);
    // The scanner reads RamWorks bank 0 whatever bank the CPU selected, so the
    // pointer is re-derived every frame, only for this Memory's own aux: a
    // caller that handed us a scratch buffer keeps it.
    auxRam = (auxRamSource_ && auxRamSource_ == mem.auxData())
           ? mem.videoAuxData() : auxRamSource_;
    // A demod armed for the PREVIOUS frame's signal must not fire onto this
    // frame's pixels; the paths below re-arm it when the mode calls for one.
    pendingCpuDemodRows_ = 0;
    pendingBurstPaint_   = false;

    // The idle gate's and the burst model's frame index; its delta paces
    // phosphor persistence. It is the EMULATED frame index (standard-aware),
    // never ++ per render(): the UI renders at the HOST monitor's refresh.
    {
        const auto& vt = pom2VideoTiming(mem.videoStandard());
        const uint64_t emuFrame = mem.videoNow() /
            (65ull * static_cast<uint64_t>(vt.scanlinesPerFrame));
        // Reads lastRenderCycle_, so it runs before that is updated below.
        decayPhosphor(emuFrame, mem.getCycleCounter());
        frameCounter  = static_cast<uint32_t>(emuFrame);
        // Rule and sources: textFlashPhase ([D] MAME apple2video.cpp:1166-1176
        // @ mame0289 rounds the ][ / ][+ 555's 2.18 Hz to 2 Hz). A scratch
        // display that is never clocked takes the live machine's phase
        // (setFlashPhaseOverride).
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
        // Two ways to be idle: the cycle counter stands still (paused,
        // breakpoint), or a Step moved it by a few cycles without publishing a
        // frame — the published state is still frozen, so the override must
        // stay. `wasIdle` keeps out a running machine rendered twice inside one
        // published frame; `<= 8` cycles means "a Step", not "a resume" whose
        // frame index has not ticked yet. A rewind wraps the unsigned
        // subtraction huge, which drops the override too: right there as well.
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

    // Routing state must describe the PUBLISHED frame, whose pixels are about
    // to be painted: its frame-start state plus its events. The live
    // `mem.getDisplayState()` belongs to the recording frame, already ahead —
    // also when the published frame has no events. `frameCounter > 0` = a frame
    // was published; before that the live state is the only description of the
    // screen (the display tests poke switches with no clock running).
    auto events = mem.takeVideoEvents();
    updateIdleVideoRam(mem, cycleMoved);
    Memory::DisplayState state = mem.getDisplayState();
    // A STOPPED machine publishes nothing: host pokes ($C051 from the debugger,
    // the AI server, the paint editor) are folded in by applyIdleSwitchOverride.
    if (!events.empty() || frameCounter > 0) {
        state = mem.getDisplayStateAtFrameStart();
        // Events stamped at scanline kHeight happened in VBL: they describe
        // the NEXT frame, and both replays (renderBeamRacing,
        // fillCompositeSignal) skip them too.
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
    // The MIXED text band is patched exactly when fillCompositeSignal left
    // scanlines [160,192) black for some band (`mixedBandLeftBlack_`, read by
    // the patch gates below). Not the frame's final state: a guest may leave
    // mixed mode INSIDE the band (`$C052` at scanline 170). Not "any band was
    // mixed graphics": that repaints a band that was fully demodulated.

    // ColorCompositeOE hands the 14.318 MHz bitstream to MainWindow's GLSL pass
    // (gate: signalProduced()) and keeps the NTSC-LUT render as the fallback
    // when the shader is unavailable. The CPU demods overwrite all of frame80,
    // so the painters are skipped for them.
    // Full-screen TEXT is the painters' crisp mono, except: OE-CPU demodulates
    // it with textSharp off, as the GPU shader does; AppleWin's TV decodes it
    // through its black-and-white table, over the painters' frame. AppleWin
    // decodes every frame that shows ANY graphics, whatever its last switch.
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

    // One event log (a copy: re-rendering one frame at 60 Hz over 50 Hz PAL is
    // safe) feeds BOTH the RGBA beam-racing path and the signal builder below.
    bool repainted = !cpuDemodGfx;
    if (!cpuDemodGfx) {
        if (events.empty()) {
            // Repaint unless the very same full-screen text frame is already
            // in the framebuffer. Beam-raced frames are never skipped.
            repainted = !beamCuts_.empty() || !staticTextFrameUnchanged(mem, state);
            if (repainted) renderInternalBeamTime(mem, state);   // = renderInternal, banded
        } else {
            // Publishes no key: no single whole-frame text state describes it.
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

    // The 17-tap FP demod (~1-2 ms) is DEFERRED to finishPendingCpuDemod(), out
    // of the caller's stateMutex: it reads signalBuf and writes frame80, both
    // display-owned and shared with the AI server's /screen under demodMutex.
    // The mixed text band is patched HERE (it reads guest RAM, so it needs the
    // lock); the demod then rewrites only rows [0, 160), so the patch survives.
    if (oeCpu && signalProducedFlag && (!state.textMode || oeDemodsText)) {
        if (mixedBandLeftBlack_) {
            patchMixedTextBand(mem, state, events);
            scheduleCpuDemodInto80(kMixedTextFirstScanline);
        } else {
            scheduleCpuDemodInto80(kSignalHeight);
        }
    }

    // Same gate as the CPU twin above: a frame that ENDS in TEXT with Sharp
    // text on is shown from the painters' framebuffer, band or not. Spelled
    // with textSharp, not oeDemodsText: that one is the CPU mode's and is
    // always false here.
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
    // Runs after render() returned (pixels(), or MainWindow once it has dropped
    // stateMutex) and rewrites frame80. Frames that arm it publish no key, so
    // this is normally a no-op: whoever writes the framebuffer invalidates.
    framebufferMutated();
}

void Apple2Display::demodCompositeForCapture()
{
    if (hiResMode != HiResMode::ColorCompositeOE) return;
    if (!signalProducedFlag) return;
    // Where the GPU path itself presents the framebuffer (mixed graphics+text,
    // sharp TEXT), pixels() is already correct.
    if (mixedCompositeUsesFb_) return;
    if (lastRenderState_.textMode && oeDemod_.textSharp) return;
    // From here the capture owns the framebuffer and width() jumps to 560.
    // scheduleCpuDemodInto80 drops the static-text key, so the next render()
    // rebuilds the display's own image instead of skipping.
    scheduleCpuDemodInto80(kSignalHeight);
}

// ─── Text mode ────────────────────────────────────────────────────────────

// Built-in 5×7 ASCII font, $20-$7F, 8 bytes per glyph (top→bottom). Bit 4 is
// the LEFTMOST dot, bit 0 the rightmost (the reverse of a csbits ROM row).
// Lowercase falls back to uppercase in resolveGlyph().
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
    // $61-$7A has no patterns: real lowercase needs a character ROM
    // (roms/apple2e_char.rom; a ][+'s: roms/apple2_char.rom).
};

bool Apple2Display::textFlashPhase(const Memory& mem)
{
    // [B] Sather, Understanding the Apple IIe, p. 3-19 Table 3.3 (page image):
    // "Flash cycle 1.87 Hz, Vertical freq./32" — 16 frames a phase (1.56 Hz at 50 Hz); [D] MAME PR #14554, checked on a real //e. ][/][+:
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
//   $40-$7F  flashing  ─ low 6 bits = char index (alternates inverse/normal;
//                        rate: textFlashPhase). On a //e with ALTCHAR on it
//                        is mousetext, from the ROM's own $40-$7F slots.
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

    // Entries 0x61-0x7F are zero-filled: what is left of them after the fold
    // above ($7B-$7F) draws a blank cell, preferable to the box.
    if (ascii >= 0x20 && ascii <= 0x7F) {
        std::memcpy(out, &kAscii5x7[(ascii - 0x20) * 8], 8);
    } else {
        const uint8_t box[8] = { 0x1F, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1F, 0 };
        std::memcpy(out, box, 8);
    }
}

// A glyph of the character ROM, which `Memory::loadCharRom` has normalised to
// AppleWin-style csbits: one byte a row, bit 0 = LEFTMOST pixel, 1 = lit.
//   $00-$3F  already flipped to inverse video; $80-$FF stored as normal video.
//   $40-$7F  2 KB part: the normal-looking pattern, XORed with 0x7F in the
//            second flash phase. 4 KB set: iieGlyphCode; with ALTCHAR its own
//            slots (stock sets store inverse lowercase at $60-$7F).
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

    // NO lowercase fold: whatever the dump has at the code IS what the screen
    // shows. [B] Videx Lower Case Chip manual (Nov 1980) pp. 4-1/4-2 (text layer),
    // the original Apple map: 64 glyphs, "Characters 80 - BF are identical to
    // characters C0 - FF", so $E1 ('a') shows the '!' of $21, NOT the 'A' of
    // $C1 (videx_lowercase_char_rom asserts $E1 == $A1 at the ROM level). MAME
    // and AppleWin draw the punctuation too.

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

// The glyph resolver of every text painter. Returns the cell's 8 rows as 7-bit
// lit masks: bit `gx` (0 = leftmost) set ⇔ pixel gx is lit, inverse and flash
// already applied, for a character ROM and the built-in font alike.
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

// Phosphor for the monochrome modes. RGB is the fully-lit colour; decay is the
// multiplier on the history buffer per EMULATED frame (0.0 = no afterglow,
// 1.0 = freeze). phosphorFor is an explicit switch, never a table indexed by
// the HiResMode value; non-mono modes get a harmless white.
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
//     y 0.578, computed).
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

// The crisp text painters' lit colour: on a monochrome pipeline, the SAME
// phosphor tint as the graphics painters. Tint only, no persistence history:
// staticTextFrameUnchanged skips text repaints, which a decay would contradict.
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
    // MAIN RAM only, even with 80STORE+PAGE2: [B] Sather IIe p. 8-26 (page
    // image): the aux data "is not used unless 80COL is set" (renderText80).
    // The page base is videoTextPage2() = page2 && !80store (MAME
    // use_page_2(), :411).
    const uint8_t* ram = mem.data();

    const bool flashPhase = flashPhase_;   // 0 = invert as stored, 1 = flipped back to normal

    // 2 KB ROM = II/II+ (no mousetext); 4 KB+ = //e.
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

// Le Chat Mauve / Video-7 "foreground-background" colour TEXT: renderText's
// glyphs at 560 dots into `frame80`, each cell's two colours from aux RAM.
// [D] MAME `apple2video.cpp` @ e1479b7a, text_update :788-791 selects it on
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
            const uint8_t src    = ram[rowAddr + col];
            const uint8_t attr   = aux[rowAddr + col];
            const uint32_t hi = pom2::video::kChatMauveLoResPalette[(attr >> 4) & 0x0Fu];
            const uint32_t lo = pom2::video::kChatMauveLoResPalette[attr & 0x0Fu];
            const uint32_t fg = auxHiIsForeground ? hi : lo;   // Video-7 : Eve TXT16
            const uint32_t bg = auxHiIsForeground ? lo : hi;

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
    // MAIN RAM only, even with 80STORE+PAGE2 (see renderText).
    const uint8_t* ram = mem.data();

    // The card's table: same indices, but 5 and 10 are two distinct greys
    // (one grey in the composite palette).
    const bool useChatMauve = (hiResMode == HiResMode::ChatMauveRGB) && (chatMauve != nullptr);
    const uint32_t* palette = useChatMauve ? chatMauvePalette() : compositePalette();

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
// is the 560-wide frame80.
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

    // Monochrome: each nibble is its repeating 4-bit pattern at 14.318 MHz,
    // indexed at the ABSOLUTE sample position (locked to the subcarrier, not
    // restarted per 7-dot half-cell); paintLoResDouble has the same rule.
    // [C] The phases are the //e video ROM's own (342-0265-A, every byte and column compared
    // 2026-12-30). [B] Sather IIe pp. 8-12, 8-27 (page images): rotated two bits when H0 = 1.
    // [D] MAME `lores_update<Double>` (apple2video.cpp:719-720 @ mame0289), the same:
    //     aux  = (NIBBLE(vaux) * 0x111) & 0x007f    → dot absX = aNib[absX & 3]
    //     main = (NIBBLE(vram) * 0x0880) & 0x3f80   → dot absX = mNib[(absX+1) & 3]
    // (the odd-column `>>2` / `0x2220` variants are the same two rules
    // re-aligned to the absolute 4-sample grid, since 14 ≡ 2 mod 4).
    // Never apply the COLOUR path's `rotl4` to this BIT STREAM: it is what the
    // stream demodulates to (MAME's square filter turns aNib[absX&3] into
    // rotl4(aNib,1); [C] AppleColor demo $A89F: aux stored ror 1), and twice
    // is 90° of hue and one 560-dot column too far.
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
// Bit 0 of an HGR byte is the LEFTMOST pixel, bit 6 the RIGHTMOST, bit 7 the
// half-dot delay flag. Three building blocks (Apple2VideoDecode.h):
//
//   1. Bit doubler: 7 bits → a 14-bit word, 560 sub-pixels a line at 14.32 MHz.
//   2. Half-dot delay (bit 7): the word shifts left by 1 sub-pixel, the top bit
//      of the previous byte's word feeding bit 0. [B] On a //e the
//      timing HAL loads the byte one 14M late (UtAIIe p. 8-22 notes 6
//      and 9; ~70 ns, 90° of chroma): "delayed extends undelayed, and
//      undelayed cuts off delayed" (p. 8-34; page images).
//   3. 7-bit sliding window, 3 bits of left context, into a 128-entry LUT
//      (verbatim from MAME) whose byte packs one lo-res palette index per NTSC
//      phase; `rotl4b(byte, x)` extracts the one of sub-pixel x mod 4.
//
// Pairs are averaged into 280 framebuffer pixels (the chroma-bandwidth limit
// of a CRT). renderMonoGraphics keeps all 560 dots, luminance only.

namespace {

} // namespace

void Apple2Display::renderHiRes(Memory& mem, const Memory::DisplayState& state,
                                int firstScanline, int lastScanline,
                                int writeCol0, int writeCol1)
{
    // Column window in framebuffer pixels (7 a byte). The scanline is always
    // decoded in full, so the artifact window keeps its neighbour-byte context
    // across a split; only the write-back is clipped to [px0, px1).
    const int px0 = std::clamp(writeCol0, 0, 40) * 7;
    const int px1 = std::clamp(writeCol1, 0, 40) * 7;
    if (px0 >= px1) return;
    // MAIN RAM only, even with 80STORE+HIRES+PAGE2: aux HGR is shown by DHGR
    // alone (renderDhgr). MAME hgr_update reads only m_ram_ptr (:848 @ mame0289).
    const uint8_t* ram = mem.data();

    // IIe, AN3 low + 80COL off: no half-dot delay, no orange-blue, as on a
    // rev-0 board. [B] UtAIIe p. 8-22 note 5 (page image): "FRCTXT' low
    // forces undelayed processing of HIRES40"; [D] MAME :827 @ mame0289 the
    // same. `state.dhgr` true here always means that: DHGR proper is gated on
    // `eightyCol`, and a II+ has `state.dhgr=false`.
    const uint8_t bit7Mask = state.dhgr ? uint8_t{0x7F} : uint8_t{0xFF};

    HiResMode effMode = hiResMode;
    // ChatMauveRGB with a card never gets here (renderInternalBandImpl routes
    // it to the 560-dot painters); without one it is composite on the wire.
    // ColorCompositeOE: the fallback picture when the GLSL shader is missing.
    if (effMode == HiResMode::ChatMauveRGB) effMode = HiResMode::ColorNTSC;
    if (effMode == HiResMode::ColorCompositeOE ||
        effMode == HiResMode::ColorCompositeOECpu)        effMode = HiResMode::ColorNTSC;
    // ColorAppleWin: only render()'s fallback when no signal was produced.
    if (effMode == HiResMode::ColorAppleWin)              effMode = HiResMode::ColorNTSC;

    if (effMode == HiResMode::ColorNTSC
        || effMode == HiResMode::ColorCompMedium
        || effMode == HiResMode::ColorComp4Bit) {
        // [D] MAME-style 7-bit window: the current sub-pixel at bit 3, 3 bits
        // of context on either side.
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

        // Decode tables, built once WITH the functions they replace, so the
        // output is bit-identical (pom2_bench framebuffer hash is the check):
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

            // `w` holds up to 3 + 14 + 14 = 31 bits. Nothing follows column 39: [B]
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

            // The whole row, since the cache holds whole rows; only the
            // write-back below is clipped to [px0, px1).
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
// 80 cells × 7 dots = 560. Aux RAM holds the EVEN columns (0,2,…), main RAM
// the ODD ones, at the same address. PAGE2 picks the page unless 80STORE is
// on: it then steers the CPU's bank, and the display stays on page 1.
// ALTCHAR is a no-op on the built-in 5×7 font.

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
        const uint16_t rowAddr = textRowAddress(row, videoTextPage2(state));
        for (int col = 0; col < 40; ++col) {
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
// 560 dots a line: byte c of aux gives dots [c*14 .. c*14+6], byte c of main
// dots [c*14+7 .. c*14+13], bit 0 leftmost. [B] Apple
// IIe Technical Note #3 (text): "the most-significant bit of each byte is
// not used": the composite and mono paths read only bits 0..6. The RGB card's
// paths are the exception — its Mixed mode reads bit 7 as the mux select,
// and its 160 mode uses all eight bits (two codes a byte).
//
// Three color paths, picked by `hiResMode`:
//
//   ColorNTSC   — [D] composite artifact decode, as HGR's, on the raw
//                 560-dot stream with `rotl4b(value, absX+1)`: the
//                 `+1` is MAME's `is_80_column = 1` for DHGR in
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
//                  of ChatMauvePalette.h), whose greys 5 and 10 differ.
//
//   Mono*       — each dot = luminance bit × phosphor tint, over the
//                 `persistenceL80` history shared with HGR / GR.

void Apple2Display::renderDhgr(Memory& mem, const Memory::DisplayState& state,
                               int firstScanline, int lastScanline)
{
    const uint8_t* main_ = mem.data();
    const uint8_t* aux_  = auxRam ? auxRam : main_;

    const HiResMode m = hiResMode;
    const bool monochrome = (m == HiResMode::MonoWhite ||
                             m == HiResMode::MonoGreen ||
                             m == HiResMode::MonoAmber);
    // ChatMauveRGB without a plugged card is composite on the wire.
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
            // [D] As MAME `apple2video.cpp:545-563 @ mame0289` for DHGR.
            const int lutRow = (m == HiResMode::ColorCompMedium) ? 1 : 0;
            const bool squareFilter = (m == HiResMode::ColorComp4Bit);
            // MAME's words[col] = (vaux & 0x7f) | ((vram & 0x7f) << 7);
            for (int c = 0; c < 40; ++c) {
                const uint8_t auxB  = aux_ [rowAddr + c] & 0x7Fu;
                const uint8_t mainB = main_[rowAddr + c] & 0x7Fu;
                pairs[c] = static_cast<uint16_t>(auxB | (mainB << 7));
            }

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
            // max(target, history), as renderMonoGraphics; decayPhosphor()
            // has already faded the history for this frame. MonoAmber's 0.96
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
                //     gives each code three dots: 480 wide between two 40-dot
                //     black margins (its own comment: the aspect ratio "won't be perfect").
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
                // partial cell painted from the mixed nibble) is an
                // approximation of this. Dragon Wars encodes bit 7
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
// A 14.318 MHz (4× subcarrier) 1-bit luminance waveform, 560 samples × 192
// lines, for every mode. Decoded as Y/U/V by NtscPostProcessor's shader and
// its CPU twin, and by the AppleWin decoder.
bool Apple2Display::fillCompositeSignal(Memory& mem,
                                        const std::vector<Memory::VideoEvent>& events)
{
    // With events the signal is recomposed per beam segment, as
    // renderBeamRacing() does. `state` is mutable: the paint helpers capture it
    // by reference and see each segment's switches. Published frame's state,
    // live only before the first one (frameCounter 0), as in render().
    const bool beamRace = !events.empty();
    Memory::DisplayState state = (beamRace || frameCounter > 0)
                                     ? mem.getDisplayStateAtFrameStart()
                                     : mem.getDisplayState();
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
    // Never hoist `state.altChar` here: `state` is reassigned per segment, and
    // a mid-frame $C00E/$C00F flip must reach the glyph lookup.

    // 40-column text, each dot doubled to 2 samples. clipY0/clipY1 bound the
    // written scanlines: bandRows hands a straddled row to both bands.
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

    // 80-column text. col0/col1 are byte columns (0..40), two cells each.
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

    // HGR scanlines [first, last).
    auto paintHgr = [&](int first, int last, int col0, int col1) {
        // AN3 low suppresses the half-dot delay in plain HGR, as in renderHiRes ([B] there).
        const uint8_t bit7Mask = state.dhgr ? uint8_t{0x7F} : uint8_t{0xFF};
        uint8_t stream[kStreamLen];
        // 14 samples a byte column. The stream is built for the WHOLE scanline
        // (the half-dot delay needs its neighbour), only [col0,col1) written.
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

    // DHGR scanlines [first, last): one sample a dot, aux then main.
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

    // Lo-res block-rows [first, last), 4 scanlines each. The Apple II emits the
    // nibble as a repeating bit pattern at 4× the subcarrier; the demodulator
    // recovers the colour from it, as it does from HGR's dots.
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

    // DLGR: aux nibble on the even 7-dot half, main on the odd (MAME
    // lores_update<Double>). The RAW aux nibble, not the rotl4'd one: see
    // renderLoResDouble().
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
                    // Index by the ABSOLUTE sample (col*14+dx), never `dx & 3`:
                    // 14 ≡ 2 mod 4, so that would alternate the hue of a
                    // uniform fill from column to column. Aux runs at the
                    // absolute phase, main one sample later (MAME's 0x0880 /
                    // 0x2220 main mask starts the nibble at dot 7 of the cell,
                    // i.e. absolute phase 3).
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

    // paintSignalBand (below) paints [scanY0, scanY1) × byte columns
    // [col0, col1) for the CURRENT `state`, with renderInternalBand()'s decision
    // tree; every painter honours the column window (plain bit emitters, no
    // artifact window: the demodulation is downstream).
    //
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
            // Block rows are rounded outward and the painters clip to
            // [lo, hi), as bandRows does for a straddled text row.
            const bool isDlgr   = mem.isIIE() && state.eightyCol && state.dhgr;
            // [D] The demod's colour reference advances one 14.318 MHz sample in
            // every 80-column mode, DLGR included (MAME apple2video.cpp:738
            // @ mame0289 `render_line(..., monochrome, Double)`).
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

    // The SAME decomposition as the RGBA path's (forEachBeamSegment).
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
// painter runs: rows showing text or a card's picture must fade too. The
// painters only merge, max(target, history).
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
