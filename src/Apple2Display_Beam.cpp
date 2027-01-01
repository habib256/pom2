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

// Apple2Display — beam-raced replay. One concern: turning a frame's
// soft-switch event log into per-band, per-column segment paints.
//
//   usesLegacyPath        which states render 280-wide (frame) vs 560
//                         (frame80) — and why the Chat Mauve pins 560
//   renderInternalSegment one (band × column window) paint, save/restore
//                         column bounding for the 560-wide painters
//   forEachBeamSegment    events → ordered per-line segments (+ the Chat
//                         Mauve latch replayed from the same log)
//   renderBeamRacing      the RGBA consumer (the composite signal path
//                         has its own replay in fillCompositeSignal)
//
// Shared page/band helpers: Apple2Display_Internal.h.

#include "Apple2Display.h"

#include "Apple2Display_Internal.h"
#include "Apple2VideoDecode.h"
#include "LeChatMauveCard.h"
#include "Memory.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <vector>

using namespace pom2::a2disp;

// See Apple2Display.h (Stopped-machine soft switches). Only the fields that
// moved since the last render with the CPU running are copied; a change made
// while it still ran is the published frame's (and the replay's) to describe.
bool Apple2Display::applyIdleSwitchOverride(Memory::DisplayState& s,
                                            Memory& mem) const
{
    if (!cpuIdle_) return false;
    // Beam view: the picture IS the machine at this cycle. A switch thrown
    // while stopped is already in the frame in progress's events, at the
    // beam, and shows from there down as the beam moves on.
    if (mem.beamViewActive()) return false;
    bool changed = false;
    const Memory::DisplayState live = mem.getDisplayState();
    const Memory::DisplayState& was = liveStateAtRun_;
    if (live.textMode    != was.textMode) { s.textMode    = live.textMode; changed = true; }
    if (live.mixedMode   != was.mixedMode) { s.mixedMode   = live.mixedMode; changed = true; }
    if (live.page2       != was.page2) { s.page2       = live.page2; changed = true; }
    if (live.hiRes       != was.hiRes) { s.hiRes       = live.hiRes; changed = true; }
    if (live.eightyCol   != was.eightyCol) { s.eightyCol   = live.eightyCol; changed = true; }
    if (live.an3         != was.an3) { s.an3         = live.an3; changed = true; }
    if (live.altChar     != was.altChar) { s.altChar     = live.altChar; changed = true; }
    if (live.dhgr        != was.dhgr) { s.dhgr        = live.dhgr; changed = true; }
    if (live.eightyStore != was.eightyStore) { s.eightyStore = live.eightyStore; changed = true; }
    if (live.an0         != was.an0) { s.an0         = live.an0; changed = true; }
    if (live.an2         != was.an2) { s.an2         = live.an2; changed = true; }
    return changed;
}

void Apple2Display::updateIdleVideoRam(Memory& mem, bool cycleMoved)
{
    constexpr size_t bytesPerBank = 0x0800 + 0x4000;
    // Beam view: a single step is the machine moving, not a host edit — the
    // picture stays beam-timed and the reference copy is taken again.
    const bool capture = !cpuIdle_ || (cycleMoved && mem.beamViewActive());
    if (capture) {
        // Only a frame with beam-time RAM needs an input copy for pause.
        if (!mem.videoWriteLogArmed()) {
            liveVideoRamAtRun_.clear();
            idleVideoRamEdited_ = true;
            return;
        }
        liveVideoRamAtRun_.resize(bytesPerBank * 2);
        idleVideoRamEdited_ = false;
    } else if (cycleMoved || liveVideoRamAtRun_.empty()) {
        idleVideoRamEdited_ = true;
        return;
    } else if (idleVideoRamEdited_) {
        return;
    }
    size_t offset = 0;
    for (const uint8_t* bank : {mem.data(), mem.videoAuxData()}) {
        const auto checkOrCopy = [&](size_t address, size_t count) {
            auto* saved = liveVideoRamAtRun_.data() + offset;
            if (!capture) {
                if (std::memcmp(saved, bank + address, count) != 0)
                    idleVideoRamEdited_ = true;
            } else {
                std::memcpy(saved, bank + address, count);
            }
            offset += count;
        };
        checkOrCopy(0x0400, 0x0800);
        checkOrCopy(0x2000, 0x4000);
    }
}

bool Apple2Display::usesLegacyPath(Memory& mem, const Memory::DisplayState& state) const
{
    // Keep in step with the early-return branches of renderInternalBandImpl.
    const bool cm = chatMauveActive();
    // Under the card the WHOLE frame is 560-domain (renderInternalBandImpl
    // doubles its 280 bands into frame80 during a replay): all segments must
    // compose in the SAME buffer, or the one the LAST segment set is shown.
    if (cm || force560_) return false;
    if (isMonochrome() && !state.textMode) return false;

    // The IIe 80-col block returns (non-legacy) for every sub-state except
    // its fall-through: !textMode && !dhgr && !mixedMode (plain 40-col HGR /
    // lo-res, which drops to the legacy path even with 80COL latched on).
    if (mem.isIIE() && state.eightyCol &&
        (state.textMode || state.dhgr || state.mixedMode))
        return false;

    return true;
}

void Apple2Display::renderInternalSegment(Memory& mem, const Memory::DisplayState& state,
                                          int scanY0, int scanY1, int col0, int col1)
{
    if (scanY0 >= scanY1 || col0 >= col1) return;

    if (col0 == 0 && col1 == 40) {
        renderInternalBand(mem, state, scanY0, scanY1);
        return;
    }

    // ── 560-wide IIe / Le Chat Mauve mode, column-bounded by save/restore ──
    // The 560-dot painters have cross-column context: the band is painted full
    // width into frame80, and the columns OUTSIDE [px0,px1) are snapshotted
    // first and restored after. One byte column = 14 frame80 dots.
    // A line that MIXES a 40-col (280) and an 80-col (560) segment is pinned
    // to frame80 by renderBeamRacing (force560_): usesLegacyPath() then
    // sends the 280 segments here too, renderInternalBand doubles them
    // across, and the restore keeps their neighbours (horizontal_split_560 § 3).
    if (!usesLegacyPath(mem, state)) {
        const int px0 = col0 * 14;
        const int px1 = col1 * 14;
        const size_t rowLen = static_cast<size_t>(kWidth80);
        const size_t nRows  = static_cast<size_t>(scanY1 - scanY0);
        std::vector<uint32_t> savedFb(nRows * rowLen);
        std::vector<uint8_t>  savedPe(nRows * rowLen);
        std::memcpy(savedFb.data(), frame80.data() + scanY0 * rowLen,
                    savedFb.size() * sizeof(uint32_t));
        std::memcpy(savedPe.data(), persistenceL80.data() + scanY0 * rowLen,
                    savedPe.size());
        renderInternalBand(mem, state, scanY0, scanY1);   // sets useFrame80_
        for (size_t r = 0; r < nRows; ++r) {
            uint32_t* fbRow = frame80.data()        + (scanY0 + r) * rowLen;
            uint8_t*  peRow = persistenceL80.data() + (scanY0 + r) * rowLen;
            const uint32_t* sFb = savedFb.data() + r * rowLen;
            const uint8_t*  sPe = savedPe.data() + r * rowLen;
            if (px0 > 0) {
                std::memcpy(fbRow, sFb, static_cast<size_t>(px0) * sizeof(uint32_t));
                std::memcpy(peRow, sPe, static_cast<size_t>(px0));
            }
            if (px1 < kWidth80) {
                std::memcpy(fbRow + px1, sFb + px1,
                            static_cast<size_t>(kWidth80 - px1) * sizeof(uint32_t));
                std::memcpy(peRow + px1, sPe + px1,
                            static_cast<size_t>(kWidth80 - px1));
            }
        }
        return;
    }

    // ── Legacy 280-wide path, clipped to byte columns [col0, col1) ──────
    // The legacy tail of renderInternalBandImpl, with the column window.
    setUseFrame80(false);
    int gLo = 0, gHi = 0, tLo = 0, tHi = 0;
    if (state.textMode) {
        if (bandRows(scanY0, scanY1, 0, 24, &tLo, &tHi))
            renderText(mem, state, tLo, tHi, col0, col1, scanY0, scanY1);
    } else if (state.hiRes) {
        if (bandScanlines(scanY0, scanY1, 0, 192, &gLo, &gHi))
            renderHiRes(mem, state, gLo, gHi, col0, col1);
        if (state.mixedMode && bandRows(scanY0, scanY1, 20, 24, &tLo, &tHi))
            renderText(mem, state, tLo, tHi, col0, col1, scanY0, scanY1);
    } else {
        if (bandScanlines(scanY0, scanY1, 0, 48 * 4, &gLo, &gHi))
            renderLoRes(mem, state, gLo / 4, (gHi + 3) / 4, col0, col1, gLo, gHi);
        if (state.mixedMode && bandRows(scanY0, scanY1, 20, 24, &tLo, &tHi))
            renderText(mem, state, tLo, tHi, col0, col1, scanY0, scanY1);
    }
    // The text tints (a VidHD's $C022), over the columns this segment owns;
    // renderInternalBand runs them for a full-width band.
    textTintPass(mem, state, scanY0, scanY1, col0 * 7, col1 * 7);
}

// A mid-line soft switch's VISIBLE column depends on WHICH switch it is:
//   PAGE2 / 80STORE / HIRES / 80COL  hpos - 24 (kVideoAccessColumnOffset)
//   AN3 / DHGR    hpos - 24 with 80COL on, hpos - 25 with it off
//   ALTCHAR       hpos - 25
//   TEXT / MIXED  hpos - 23
// [A] Logic analyser on a real PAL //e rev B (S. Champailler, Accurapple
//     logic_ana @ 69f45f3): a LORES/HIRES flip in bus cycle N reaches the
//     LS166 on the load of the byte fetched in N + 1, i.e. hpos - 24 with the
//     access stamped on N — the same pipeline as a store to video RAM.
// [A] arekkusu42's BEAMPOS (VidModes disk, 2026-04-21), $C019's edge against
//     the floating bus: passes on //e and //c only with the one-cycle lead of
//     $C019 / the //c's VBLINT (Memory.cpp). That lead and these columns move
//     TOGETHER, or every program that syncs on $C019 (French Touch's) shifts.
// Never move one kind against one demo: calibrate all French Touch parts at
// once with grouik_sync_probe. Older figures (-25 for PAGE2 / HIRES) are the
// same placement before the re-anchoring of 2026-11-08: history and eye checks
// in docs/dev/display-beam-columns.md § Evidence. Pinned by
// raster_switch_kind_offset, ft_loader_sync and vbl_edge_phase.
//
// This is a column, not a dot: the 7 dots the double-res picture starts early
// are noteDoubleResRows' business.
static int beamColForEvent(const Memory::VideoEvent& e, VideoStandard vstd,
                           bool eightyColNow)
{
    int col = Apple2Display::frameCycleToPos(e.emuCycle, vstd).byteCol;
    switch (e.kind) {
        case Memory::VideoEventKind::Dhgr:    // derived DHIRES state
        case Memory::VideoEventKind::An3:     // $C05E/$C05F  (AN3/DHIRES)
            // Two effects, two columns:
            //  * 80COL ON — AN3 turns double hi-res on or off, i.e. the aux
            //    loads, on 80COL's own schedule: hpos - 24, with PAGE2. This
            //    is the placement DIX's OLDSKOOL raster bands were checked
            //    against by eye; not measured on a board.
            //  * 80COL OFF — AN3 only masks HGR's half-dot delay (bit 7), and
            //    that reaches the byte fetched IN the access cycle, one column
            //    earlier: hpos - 25. [A] Logic analyser on a real PAL //e rev
            //    B (S. Champailler, Accurapple video_scanner/
            //    test_p_line88.lac @ 69f45f3, driven by multi_tests.s test_P:
            //    LDA AN3OFF / LDA $01 / LDA AN3ON mid-line in HGR): the IOU's
            //    AN3 pin moves 0.8 us into the access, and the first byte
            //    delayed again after AN3ON is the 2nd LDPS from the access
            //    (+1.30 us), the load of the byte fetched in that cycle; a
            //    bit-7 byte loaded while AN3 is off is not delayed.
            // Subtracting after the [0,40] clamp equals clamping hpos - 25; a
            // switch thrown in HBL stays at column 0.
            if (!eightyColNow) col = std::max(col - 1, 0);
            break;
        // PAGE2 / 80STORE / HiRes / 80COL: hpos - 24.
        // French Touch's DIX, the release built for real PAL machines ("IRL
        // machines PAL", loader.a), timings tuned on them, hence [A]. Offsets
        // here are as read BEFORE the $C019 lead, one more than today's:
        // [A] Crazy Cycles II part 1 flips pages 8 times a line, 5 cycles
        //     apart (`LDA (CELLn),Y`), for 8 cells x 5 bytes = 40 columns:
        //     whole at -25 (grouik_sync_probe § 7, "cell-grid phase"), at -24
        //     a black sliver at column 0 and a 4-byte last cell.
        // [A] Mad Effect's silhouette edge (the `LDA $C055` after an HBL
        //     `LDA $C054`, routine.a) sweeps beam cycles 40..64: all on
        //     screen only for an offset in [25, 40]. The sweep that gave -24 on
        //     2026-07-31 used a standalone MADEF.dsk of unknown build: its
        //     source ships a "REAL PAL APPLE II" and an "APPLEWIN/A2PC" RET_VBL
        //     a few cycles apart, and that disk is no longer in the tree.
        // HiRes, like PAGE2, changes the ADDRESS the scanner fetches. OLDSKOOL
        // FORT ET VERT (only mid-line switches: HiRes at beam cycles 25/26;
        // its AN3 writes all fall in HBL) and Mad Effect 2 (LoRes reads at
        // cycles 22-32) were checked by eye in POM2 by the user on 2026-11-08,
        // not measured on hardware: right with PAGE2 + HiRes at -25, while at
        // -24 OLDSKOOL (6502-only: unenhanced //e) sat 2 columns off and Mad
        // Effect 2's first column was wrong from top to bottom.
        // [A] Logic analyser on a real PAL //e rev B (S. Champailler,
        //     Accurapple logic_ana/ls166.csv @ 69f45f3, read off 2026-11-08):
        //     mid-line BIT $C056 and BIT $C057, twice each, change the LS166's
        //     load on the 3rd LDPS after the access cycle starts — HIRES's
        //     one-14M-late load (+2.296 us against +2.224) included — while a
        //     TEXT flip on the same machine first shows on the 4th: HiRes is
        //     one byte left of TEXT.
        // [A] 80COL ($C00C/$C00D), ls166.csv @ 69f45f3 again: after a mid-line
        //     STA $C00D the first aux load (PHASE 0's extra LDPS) comes
        //     +1.73 us after the write cycle starts, and its main partner is
        //     the 3rd LDPS — the byte a PAGE2 flip on that cycle reaches;
        //     STA $C00C drops the aux load at the same place.
        case Memory::VideoEventKind::HiRes:
        case Memory::VideoEventKind::Page2:
        case Memory::VideoEventKind::EightyStore:
        case Memory::VideoEventKind::EightyCol: {
            const VideoTiming& t = pom2VideoTiming(vstd);
            const int hpos = static_cast<int>(
                e.emuCycle % static_cast<uint64_t>(t.cyclesPerScanline));
            col = std::clamp(hpos - kVideoAccessColumnOffset, 0, 40);
            break;
        }
        // TEXT ($C050/$C051) and MIXED ($C052/$C053) reach the screen ONE
        // cycle after a PAGE2 flip made on the same cycle, so they land one
        // column RIGHT of the PAGE2 mapping: hpos - 23.
        // [A] tomcw, AppleWin GH#656 (2019), real //e PAL photos: after
        //     Sather's VBL sync, `LDA $C055/$C054` on line 0 and
        //     `LDA $C050/$C051` on line 7 at the same phase — the GR box is
        //     one column right of the PAGE2 box; AppleWin Video.cpp
        //     "Only 1-cycle delay for VF_TEXT & VF_MIXED mode changes
        //     (GH#656)", Video.cpp:218 @ d3c98bae. sosaria7 (appleinpc#9): "There
        //     is no delay except TXTCLR, TXTSET, MIXEDCLR, MIXEDSET".
        // [A] arekkusu42, "VIDMODE LATENCY" photos, MAME PR #15247 (//e, ][+,
        //     IIgs; a //c PAL is thanked, not shown): TEXT and MIXED 3 PH0 cycles vs PAGE2 2
        //     (marked "glitching, approximate") — MAME apple2video.cpp
        //     txt_w/mix_w delayed_update(3) (:237, :247) vs scr_w
        //     delayed_update(2) (:256) @ mame0289.
        // [A] Logic analyser on a real PAL //e rev B (S. Champailler,
        //     Accurapple logic_ana traces @ 69f45f3): GR+2 moves 2.41 us
        //     after the access cycle starts and the LS166 loads the new
        //     mode's dots on the 4th LDPS from there, one byte after the
        //     byte a PAGE2 flip can reach (video_switch_latency_test.cpp).
        // [B] Sather, Understanding the Apple IIe p. 8-11 (page image): GR+2
        //     (GR delayed two scanner clocks) selects GRAPHICS vs TEXT
        //     patterns in the video ROM; p. 8-9: MIXED switching is "delayed
        //     by two scanner clocks". A page flip only changes the next
        //     fetch's address.
        // Computed from hpos (not col+1) so a switch at hpos 25 lands at
        // column 1 and one in HBL (hpos <= 24) at column 0.
        // Audit: docs/archive/parite-apple2video-2026-11-01.md, Rapport 2.
        case Memory::VideoEventKind::TextMode:
        case Memory::VideoEventKind::MixedMode: {
            const VideoTiming& t = pom2VideoTiming(vstd);
            const int hpos = static_cast<int>(
                e.emuCycle % static_cast<uint64_t>(t.cyclesPerScanline));
            col = std::clamp(hpos - (kVideoAccessColumnOffset - 1), 0, 40);   // PAGE2 + 1
            break;
        }
        // ALTCHAR ($C00E/$C00F): ONE column LEFT of PAGE2, hpos - 25 — with
        // AN3 under 80COL off, two columns left of TEXT.
        // [A] arekkusu42's VIDSYNC (VidModes_260421, src/VIDSYNC.S: one
        //     65-cycle loop for every switch, `STY $C0xx` on, `STA $C0yy-128,X`
        //     off five cycles later, over a 5-column box drawn between
        //     chevrons) photographed on a real //e Enhanced, MAME PR #15247,
        //     "VIDMODE LATENCY" (page image): the box shows the five Apple
        //     logos ALTCHAR selects exactly between the chevrons, as the
        //     PAGE2 row shows its five 2's. The program compensates each
        //     switch's latency itself — traced in POM2 on that disk
        //     (SHA-256 c71c5e0c…), the `on` writes land at hpos 39 (TEXT,
        //     MIXED), 40 (PAGE2, HIRES, 80STORE) and 41 (ALTCHAR, AN3,
        //     80COL) — so a switch whose box sits between the chevrons
        //     starts at column 16: hpos 41 - 25. The table beside the
        //     photographs lists the latencies as TEXT/MIXED 3, PAGE2 2,
        //     ALTCHAR 1 (IIgs scale, "//e -1"): the same order.
        // [D] MAME apple2video.cpp @ mame0289: altcharset_w (:318) and an3_w
        //     (:283) delayed_update(1), scr_w (2), txt_w (3), less
        //     m_delay_bias 1 on a //e (:101).
        // [B, inferred] 80 columns: the change starts at the MAIN half of
        //     this column. Sather, Understanding the Apple IIe, p. 8-14 (page
        //     image): the aux byte is on the video bus during PHASE 0, the
        //     motherboard byte after it falls, and RA9/RA10 follow ALTCHRSET
        //     with the IOU's propagation delay only (p. 8-13): a PHASE 0
        //     write is too late for its own cycle's aux byte. [D] MAME's TODO
        //     in that PR (seven 14M later) agrees. A byte-column split cannot
        //     show it: the aux cell changes here too, one 80-column character
        //     early. [F] unmeasured; settled by the photograph's TXT80 rows.
        // From hpos, not from the clamped column, so that one thrown in HBL
        // lands at column 0.
        case Memory::VideoEventKind::AltChar: {
            const VideoTiming& t = pom2VideoTiming(vstd);
            const int hpos = static_cast<int>(
                e.emuCycle % static_cast<uint64_t>(t.cyclesPerScanline));
            col = std::clamp(hpos - (kVideoAccessColumnOffset + 1), 0, 40);   // PAGE2 - 1
            break;
        }
        default:
            // An2 (only a dual-bank character ROM reads it; [F] its column, PAGE2's here, not
            // measured) and Cut (a renderer band edge
            // placed by the video write log's own rule) stay on the base.
            break;
    }
    return col;
}

int Apple2Display::eventByteColumn(const Memory::VideoEvent& event, VideoStandard standard,
                                   bool eightyCol)
{
    return beamColForEvent(event, standard, eightyCol);
}

void Apple2Display::forEachBeamSegment(
    const Memory::DisplayState& frameStart,
    std::vector<Memory::VideoEvent> events,
    VideoStandard std,
    uint8_t startLatch,
    const std::function<void(const Memory::DisplayState&, int, int, int, int,
                             uint8_t)>& paint,
    const std::function<void(int)>* beforeBand)
{
    // ── Double-buffer page flips (DROL-class) vs beam-raced page splits ──
    // A frame whose PAGE2 events all go ONE direction is a buffer flip: the
    // game then redraws the page it just hid. Without beam-time RAM the band
    // above the flip would show that page MID-REDRAW (strong flicker), so the
    // final page applies frame-wide: it is the completed buffer. Beam-raced
    // effects (DIX MODPAGE: page 1 left, page 2 right of the SAME line) flip
    // BOTH directions and keep the exact replay.
    bool pageOn = false, pageOff = false;
    for (const auto& e : events)
        if (e.kind == Memory::VideoEventKind::Page2)
            (e.value ? pageOn : pageOff) = true;
    // With beam-time RAM (`beforeBand`, the video write log) the exact replay
    // is right, and shows the tear a real machine shows.
    Memory::DisplayState start = frameStart;
    if (pageOn != pageOff && !beforeBand) {
        start.page2 = pageOn;
        events.erase(std::remove_if(events.begin(), events.end(),
                         [](const Memory::VideoEvent& e) {
                             return e.kind == Memory::VideoEventKind::Page2;
                         }),
                     events.end());
    }

    // Each event's column, computed once in push (time) order so a kind
    // whose column depends on the display state (AN3: 80COL) sees the state
    // of its own moment. Then raster order: scanline ascending, then byte
    // column (stable, so two switches at one beam position keep push order).
    std::vector<int> evCol(events.size());
    {
        Memory::DisplayState s = start;
        for (size_t i = 0; i < events.size(); ++i) {
            evCol[i] = beamColForEvent(events[i], std, s.eightyCol);
            if (events[i].kind != Memory::VideoEventKind::Cut)
                applyVideoEvent(s, events[i].kind, events[i].value);
        }
        std::vector<size_t> order(events.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            if (events[a].scanline != events[b].scanline)
                return events[a].scanline < events[b].scanline;
            return evCol[a] < evCol[b];
        });
        std::vector<Memory::VideoEvent> sortedEv; sortedEv.reserve(order.size());
        std::vector<int> sortedCol; sortedCol.reserve(order.size());
        for (size_t i : order) { sortedEv.push_back(events[i]); sortedCol.push_back(evCol[i]); }
        events.swap(sortedEv);
        evCol.swap(sortedCol);
    }

    // Per visible scanline, its column segments [prevEnd, colEnd) and the state
    // across each; the end-of-line state carries into the next line.
    struct Seg { int colEnd; Memory::DisplayState st; uint8_t latch; };
    std::array<std::vector<Seg>, kHeight> perLine;
    // Lines a Cut event starts: a band must begin there even though the
    // display state is unchanged (the RAM under it is not).
    std::array<bool, kHeight> cutAt{};

    // The Chat Mauve mode latch, replayed from the same events: a Dhgr
    // event going ON→OFF is the $C05E→$C05F rising edge of AN3, which
    // clocks the current 80COL level — the state-change view of the same
    // edges the card counted live (LeChatMauveCard::onVideoSoftSwitch).
    Memory::DisplayState cur = start;
    uint8_t latch = startLatch & 0b11;
    size_t ei = 0;
    for (int y = 0; y < kHeight; ++y) {
        std::vector<Seg> segs;
        int prevCol = 0;
        while (ei < events.size() && events[ei].scanline == y) {
            if (events[ei].kind == Memory::VideoEventKind::Cut) { cutAt[y] = true; ++ei; continue; }
            const int col = evCol[ei];
            if (col > prevCol) { segs.push_back({col, cur, latch}); prevCol = col; }
            if (events[ei].kind == Memory::VideoEventKind::Dhgr &&
                cur.dhgr && !events[ei].value)
                latch = static_cast<uint8_t>(((latch << 1) | (cur.eightyCol ? 1u : 0u)) & 0b11);
            applyVideoEvent(cur, events[ei].kind, events[ei].value);
            ++ei;
        }
        // No EMPTY [40,40) segment when the line's last event sits at column
        // 40: the composite path sets the demodulation phase from every
        // segment before it looks at the columns, so a zero-width one would
        // turn a DHGR line's hue by 90 degrees, or flag a mixed band for
        // nothing. `cur` carries the state on.
        if (prevCol < 40 || segs.empty()) segs.push_back({40, cur, latch});
        perLine[y] = std::move(segs);
    }

    // Merge adjacent scanlines with identical segmentation into one band, so
    // event-free lines and whole text / lo-res rows are painted in one go.
    auto sameState = [](const Memory::DisplayState& x, const Memory::DisplayState& z) {
        return x.textMode == z.textMode && x.mixedMode == z.mixedMode &&
               x.page2 == z.page2 && x.hiRes == z.hiRes &&
               x.eightyCol == z.eightyCol && x.altChar == z.altChar &&
               x.dhgr == z.dhgr && x.eightyStore == z.eightyStore &&
               x.an2 == z.an2;
    };
    auto sameSegs = [&](const std::vector<Seg>& a, const std::vector<Seg>& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i].colEnd != b[i].colEnd || !sameState(a[i].st, b[i].st) ||
                a[i].latch != b[i].latch)
                return false;
        return true;
    };

    int bandY0 = 0;
    for (int y = 1; y <= kHeight; ++y) {
        if (y == kHeight || cutAt[y] || !sameSegs(perLine[y], perLine[bandY0])) {
            if (beforeBand) (*beforeBand)(bandY0);
            int col0 = 0;
            for (const auto& s : perLine[bandY0]) {
                paint(s.st, bandY0, y, col0, s.colEnd, s.latch);
                col0 = s.colEnd;
            }
            bandY0 = y;
        }
    }
}

// Beam-time RAM (Memory.h § Video write log). The display paints a frame
// after the machine ran it; when the log describes the published frame,
// video RAM is rewound to the frame start, the bands are cut wherever a
// logged write changes what the beam fetched, and every replay moves RAM to
// its band before painting it (bandHook_). The destructor puts RAM back
// exactly, on every way out of render().
Apple2Display::BeamTimeRam::BeamTimeRam(Apple2Display& d, Memory& m,
                                        std::vector<Memory::VideoEvent>& events)
    : display(d), mem(m), on(false)
{
    // Built AFTER renderCardPicture, never before: a VidHD paints SHR from
    // aux $2000-$9FFF in one pass, and the rewind covers only what is below
    // $6000 (lines 0-102), so the picture would shear at ~102.
    // A pause alone keeps beam-time RAM. Host edits and single steps are
    // stamped after the published frame and must show immediately instead.
    if (d.cpuIdle_) {
        auto stoppedState = m.getDisplayStateAtFrameStart();
        if (d.idleVideoRamEdited_ || d.applyIdleSwitchOverride(stoppedState, m)) return;
    }
    // A frame with no soft-switch event cuts bands only for writes into the
    // pages it shows: a write to the hidden page cannot change the picture.
    const Memory::DisplayState st = m.getDisplayStateAtFrameStart();
    const bool page2 = st.page2 && !st.eightyStore;
    const std::function<bool(uint16_t, bool)> shown = [st, page2](uint16_t a, bool) {
        const uint16_t text = page2 ? 0x0800 : 0x0400;
        const uint16_t gfx  = page2 ? 0x4000 : 0x2000;
        const bool inText = a >= text && a < text + 0x0400;
        const bool inGfx  = a >= gfx  && a < gfx  + 0x2000;
        if (st.textMode || !st.hiRes) return inText;      // text, lo-res
        return inGfx || (st.mixedMode && inText);
    };
    on = m.videoRewindBegin(events.empty() ? &shown : nullptr);
    if (!on) return;
    mem.videoRewindTo(0);
    Memory& rm = mem;
    display.bandHook_ = [&rm](int line) { rm.videoRewindTo(line); };
    if (events.empty()) {               // full-frame paths band themselves
        display.beamCuts_ = mem.videoRewindCuts();
        return;
    }
    const uint64_t frameStart = mem.videoPublishedFrameStart();
    for (uint16_t cut : mem.videoRewindCuts())
        events.push_back({frameStart + cut * 65ull, cut,
                          Memory::VideoEventKind::Cut, false});
}

Apple2Display::BeamTimeRam::~BeamTimeRam()
{
    if (!on) return;
    mem.videoRewindEnd();
    display.bandHook_ = nullptr;
    display.beamCuts_.clear();
}

// patchMixedTextBand's no-split path. Beam-time RAM cut inside the band (a
// frame with no event keeps its cuts in beamCuts_, not in `events`): paint
// it in those bands, in the 560 domain, as the split path does, so the
// composite pipelines show a status-line write's tear as the LUT ones do.
// Otherwise moves RAM to line 160 and leaves the band to the caller. True
// when the band is painted.
bool Apple2Display::patchMixedTextByCuts(Memory& mem, const Memory::DisplayState& state)
{
    if (!std::any_of(beamCuts_.begin(), beamCuts_.end(), [](uint16_t c) {
            return c > kMixedTextFirstScanline && c < kHeight; })) {
        if (bandHook_) bandHook_(kMixedTextFirstScanline);
        return false;
    }
    force560_ = true;
    int y0 = kMixedTextFirstScanline;
    auto paintBand = [&](int y1) {
        if (y1 <= y0) return;
        if (bandHook_) bandHook_(y0);
        renderInternalSegment(mem, state, y0, y1, 0, 40);
        y0 = y1;
    };
    for (const uint16_t c : beamCuts_)
        if (c > kMixedTextFirstScanline && c < kHeight) paintBand(c);
    paintBand(kHeight);
    force560_ = false;
    setUseFrame80(true);
    return true;
}

// The left edge of a ][ / ][+ hi-res line. [B] Sather, Understanding the Apple
// II (1983), p. 8-21 text and Figure 8.10, p. 8-22 (page images): "a delayed
// pattern in the first video cycle of a display period extends bit D6 of the
// last byte of HBL scanned memory into the display". That byte ends the
// 128-byte group the line is in: $xx7F for lines 0-63, else the last byte
// SHOWN 64 lines higher ("Dot (279,0) is extended to dot (0,64)"). A //e
// "pulls the black margin to itself" ([B] Understanding the Apple IIe p. 8-34,
// page image).
// The RIGHT edge, column 39 delayed, has two readings for a ][, both [B] and
// page images: the 1983 book p. 8-21, always cut by VIDEO BLANKING, "it is
// predictable"; the //e book pp. 8-24 and 8-34, cut or not by the MSB of the
// first byte of HBL. POM2 cuts it always, as on a //e. Settled by: a ][
// photographed with $2027 = $C0 and that byte at $00, then $80.
unsigned Apple2Display::hblDot(const Memory& mem, const Memory::DisplayState& state, int y) const
{
    if (mem.isIIE()) return 0;
    const uint8_t fetched = hblFetch_[static_cast<size_t>(y)];
    if (fetched == 3) return 0;
    const uint16_t row = hgrRowAddress(y, fetched ? fetched == 2 : videoHgrPage2(state));
    return (mem.data()[(row & 0xFF80) | ((row - 1) & 0x7F)] >> 6) & 1u;
}

// That byte is fetched at hpos 24, one cycle before column 0. A PAGE2 or HIRES
// access AT hpos 24 is seen by column 0 and too late for it (beamColForEvent);
// any other access is on the same side of both.
// [F] When that fetch was not hi-res the delay flip-flop holds a dot of a TEXT
// or LORES byte: taken as dark. Settled by: `STA $C057` at hpos 24 on a ][.
void Apple2Display::noteHblFetch(Memory& mem, const std::vector<Memory::VideoEvent>& events)
{
    if (hblFetchNoted_) { hblFetch_.fill(0); hblFetchNoted_ = false; }
    if (mem.isIIE() || events.empty()) return;
    // Without beam-time RAM a one-way page flip shows on the whole frame.
    bool on = false, off = false;
    for (const auto& e : events)
        if (e.kind == Memory::VideoEventKind::Page2) (e.value ? on : off) = true;
    const bool pinned = on != off && !bandHook_;
    Memory::DisplayState s = mem.getDisplayStateAtFrameStart();
    applyIdleSwitchOverride(s, mem);
    for (const auto& e : events) {
        if (e.kind == Memory::VideoEventKind::Cut) continue;
        const bool page = e.kind == Memory::VideoEventKind::Page2 && !pinned;
        if ((page || e.kind == Memory::VideoEventKind::HiRes) && e.scanline < kHeight &&
            e.emuCycle % 65 == static_cast<uint64_t>(kVideoAccessColumnOffset)) {
            hblFetch_[e.scanline] = !s.hiRes ? 3 : (pinned ? on : s.page2) ? 2 : 1;
            hblFetchNoted_ = true;
        }
        applyVideoEvent(s, e.kind, e.value);
    }
}

// On a //e the 80-column / double-res picture starts 7 dots of 14M LEFT of the
// 40-column one.
// [A] Logic analyser on a real //e (Accurapple video_scanner/test_c_palhal.lac
//     and test_n_palhal.lac @ 15ed7739): LDPS' falls ~345 ns after PHASE 0
//     falls in both modes, and also ~835 ns after it in double-res — the aux
//     byte, half a cycle before the main one.
// [B] Sather, Understanding the Apple IIe, p. 8-26 (page image): the left
//     blanking lasts 1/2 us longer than in DOUBLE-RES, until the motherboard
//     pattern loads. The colour phase agrees (-7 = +1 mod 4: setSignalPhase).
// [D] AppleWin (NTSC.cpp @ d3c98bae) draws both from the same place.
// It shows only where the two share a screen, so only such a frame is shifted:
// alone on the screen, either is just a picture a monitor centres.
// An RGB card shows it too:
// [A] photo of a real //e, composite and RGB screens side by side ("Applecolor
//     Monitor 100", Tech Time Traveller, youtube 4lDRv2MudvI at 23:11; the card
//     named Video-7 in MAME issue #10759): HGR MIXED over 80 columns, the text
//     starts left of the picture on both. On the RGB one 6.2 dots by the `P`,
//     whose cell opens with a dark dot: 7.
// [F] Le Chat Mauve is taken as the Video-7. Settled by: the same photo.
// A //c is taken as a //e:
// [E] R. Bettencourt, "Apple II Fonts" (kreativekorp.com), gives the 7 dots
//     for the IIc by name, with a BASIC program that shows them. (The same page
//     names the II+, which has no such mode.) Settled by: a photo on a //c.
//     Apple's own figures do not help: the //e's (Technical Reference, fig.
//     7-11) and the //c's (fig. 11-22, 11-23) are one drawing, whose 40-column
//     load falls with the FIRST 80-column one, against the //e traces above.
// Left as they were, both from the same x:
// [F] a frame with a line that is double-res on one side only. [A] a photo of
//     a real //e with $C00D / $C00C mid-line (MAME PR #15247, "VIDMODE
//     LATENCY"), at the resolution it has, does not show a plain paste of a
//     shifted segment: the 40-column character before it looks whole and no dark
//     gap follows it. Which dots fill both ends cannot be read off it.
//     Settled by: a trace of the serial output.
// [F] a card that draws the Apple's modes itself (VidHD).
void Apple2Display::noteDoubleResRows(Memory& mem, const std::vector<Memory::VideoEvent>& events)
{
    leadFrame_ = false;
    if (!mem.isIIE() || cardDrawsApple_) return;
    Memory::DisplayState start = (!events.empty() || frameCounter > 0)
                                     ? mem.getDisplayStateAtFrameStart() : mem.getDisplayState();
    applyIdleSwitchOverride(start, mem);
    if (!start.eightyCol && std::none_of(events.begin(), events.end(), [](const auto& e) {
            return e.kind == Memory::VideoEventKind::EightyCol; })) return;
    const auto isDouble = [](const Memory::DisplayState& s, int y) {
        return s.eightyCol && (s.textMode || s.dhgr || (s.mixedMode && y >= kMixedTextFirstScanline));
    };
    bool split = false;
    const auto note = [&](const Memory::DisplayState& s, int y0, int y1, int col0) {
        for (int y = y0; y < y1; ++y) {
            const bool dbl = isDouble(s, y);
            bool& row = doubleResRow_[static_cast<std::size_t>(y)];
            if (col0 == 0) row = dbl;
            else if (row != dbl) split = true;
        }
    };
    if (events.empty()) {
        note(start, 0, kHeight, 0);
    } else {
        forEachBeamSegment(start, events, mem.videoStandard(), 0b11,
            [&](const Memory::DisplayState& s, int y0, int y1, int col0, int, uint8_t) {
                note(s, y0, y1, col0);
            });
    }
    leadFrame_ = !split && std::find(doubleResRow_.begin(), doubleResRow_.end(), !doubleResRow_[0])
                               != doubleResRow_.end();
}

// The published picture of such a frame, from the finished 560 dots: after the
// demodulators and the burst, which decode each line in its own phase.
const uint32_t* Apple2Display::assembleLeadFrame()
{
    frameLead_.assign(static_cast<std::size_t>(kWidthLead) * kHeight, 0xFF000000u);
    for (int y = 0; y < kHeight; ++y) {
        uint32_t* out = frameLead_.data() + static_cast<std::size_t>(y) * kWidthLead +
                        (doubleResRow_[static_cast<std::size_t>(y)] ? 0 : kLeadDots);
        if (useFrame80_) {
            std::copy_n(frame80.data() + static_cast<std::size_t>(y) * kWidth80, kWidth80, out);
        } else {
            const uint32_t* in = frame.data() + static_cast<std::size_t>(y) * kWidth;
            for (int x = 0; x < kWidth80; ++x) out[x] = in[x / 2];
        }
    }
    return frameLead_.data();
}

void Apple2Display::renderInternalBeamTime(Memory& mem, const Memory::DisplayState& state)
{
    // renderInternal, in bands: RAM moves to each band's fetch time first.
    int y0 = 0;
    for (const uint16_t cut : beamCuts_) {
        if (bandHook_) bandHook_(y0);
        renderInternalBand(mem, state, y0, cut);
        y0 = cut;
    }
    if (bandHook_) bandHook_(y0);
    renderInternalBand(mem, state, y0, kHeight);
}

// The column in flight at a change of shift rate (Apple2VideoDecode.h §
// ShiftLoad). Which column: the one the new mode's first column follows —
// the in-flight load is the LAST of the old mode, whatever the kind. [A]
// test_g_hires_lores (Accurapple @ 15ed7739): SEGB and VID7M move one 14M
// after the RASRISE1 that follows the load at the 2nd LDPS' after a
// HIRES/LORES access, the column POM2 puts at hpos - 25, one left of the
// new mode's (hpos - 24); test_i_gr40_txt40: GR+2 and VID7M move after
// the 3rd LDPS' after a TEXT access, hpos - 24, one left of TEXT's
// hpos - 23. [B] Sather, *Understanding the Apple IIe*, p. 8-39, footnote to
// MIXED MODE SWITCHING (page image): the RAM addressing
// switches on GR+1 and, by the RAM access delay, the
// data reach the ROM "in time alignment" with its GR+2 inputs; for HIRES the
// address follows the latch and SEGB one scanner clock later, the same
// alignment. So the column in flight is the old mode's own byte, fetched
// and decoded in the old mode, only shifted at the new rate.
bool Apple2Display::singleResLoad(const Memory& mem, const Memory::DisplayState& st,
                                  int y, int col, pom2::a2v::ShiftLoad& out) const
{
    if (col < 0 || col >= 40 || y < 0 || y >= kHeight) return false;
    const uint8_t* ram = mem.data();
    out = {};
    if (st.textMode || (st.mixedMode && y >= 160)) {
        if (st.eightyCol) return false;
        out.dots = text40Pattern(mem, st, ram[textRowAddress(y / 8, videoTextPage2(st)) + col], y & 7);
        return true;
    }
    if (st.eightyCol && st.dhgr) return false;           // DHGR, DLGR
    if (st.hiRes) {
        const uint8_t b = ram[hgrRowAddress(y, videoHgrPage2(st)) + col];
        out.dots = b & 0x7Fu;                            // the ROM's MSB: dark
        out.delayed = (b & 0x80u) && !st.dhgr;           // AN3 low masks it
        return true;
    }
    const uint8_t b = ram[textRowAddress(y / 8, videoTextPage2(st)) + col];
    const unsigned nib = (y & 4) ? (b >> 4) & 15u : b & 15u;
    for (int k = 0; k < 8; ++k)                          // rotated 2 in odd columns
        out.dots = static_cast<uint8_t>(out.dots | (((nib >> ((k + 2 * col) & 3)) & 1u) << k));
    out.fast = !sevenMLores(mem, st);
    return true;
}

// Does a switch between `left` and `right` at column `col` change the shift
// rate under the column before it? `l` / `r` receive the two loads.
// [F] Sather describes the //e's timing HAL; the //c (its TMG chip) is
// assumed to shift the same way, as for 7M LORES (sevenMLores). A ][ / ][+
// shifts through its own registers, with no video ROM: not modelled.
bool Apple2Display::rateChanges(const Memory& mem, const Memory::DisplayState& left,
                                const Memory::DisplayState& right, int y, int col,
                                pom2::a2v::ShiftLoad& l, pom2::a2v::ShiftLoad& r) const
{
    return mem.isIIE() && singleResLoad(mem, left, y, col - 1, l) &&
           singleResLoad(mem, right, y, col, r) && l.fast != r.fast;
}

void Apple2Display::signalInFlightColumn(const Memory& mem, const Memory::DisplayState& left,
                                         const Memory::DisplayState& right, int col,
                                         int y0, int y1)
{
    using namespace pom2::a2v;
    // A switch at column 40 (HIRES/LORES at hpos 64, TEXT at 63) would leave
    // column 39 in flight, but forEachBeamSegment opens no segment there:
    // not modelled (docs/dev/display-beam-columns.md § The column in flight at a change of shift rate).
    if (col <= 0 || col >= 40) return;
    // [F] The MIXED band's text is painted after the demod on the paths
    // that leave it black: its rows are left alone.
    if (left.mixedMode || right.mixedMode) y1 = std::min(y1, 160);
    for (int y = y0; y < y1; ++y) {
        ShiftLoad l{}, r{};
        if (!rateChanges(mem, left, right, y, col, l, r)) continue;
        uint8_t* dst = signalBuf.data() + static_cast<size_t>(y) * kSignalWidth;
        const int x0 = (col - 1) * 14;
        const unsigned w = inFlightDots(l, x0 > 0 && dst[x0 - 1] != 0);
        for (int t = 0; t < 14; ++t) dst[x0 + t] = (w >> t) & 1u ? 0xFFu : 0x00u;
        // A delayed byte after it starts with the dot this column ended on.
        if (r.delayed) dst[x0 + 14] = dst[x0 + 13];
    }
}

void Apple2Display::renderBeamRacing(Memory& mem,
                                     std::vector<Memory::VideoEvent> events)
{
    setUseFrame80(false);
    // Frame-start latch: the value in force just before this frame's first
    // event, from the card's timestamped ring.
    const uint8_t startLatch = (chatMauve && !events.empty())
        ? static_cast<uint8_t>(chatMauve->latchBefore(events.front().emuCycle))
        : 0b11;
    Memory::DisplayState beamStart = mem.getDisplayStateAtFrameStart();
    applyIdleSwitchOverride(beamStart, mem);
    // Probe the segmentation first: a replay mixing 280-wide and 560-wide
    // segments is pinned to the 560 domain, or half the picture would go to
    // the buffer pixels() does not publish (see usesLegacyPath).
    bool anyLegacy = false, any560 = false;
    forEachBeamSegment(beamStart, events, mem.videoStandard(), startLatch,
        [&](const Memory::DisplayState& st, int, int, int, int, uint8_t) {
            (usesLegacyPath(mem, st) ? anyLegacy : any560) = true;
        }, bandHook());
    force560_ = anyLegacy && any560;
    // A clipped HGR row has neighbours from its own page, and the LORES
    // painter has none: re-decode, from the dots actually sent, the pixels
    // whose composite window sees across a graphics switch — two either
    // side, and the whole column before the switch when that column was in
    // flight under a change of shift rate (Apple2VideoDecode.h § ShiftLoad).
    const bool lut = hiResMode == HiResMode::ColorNTSC ||
                     hiResMode == HiResMode::ColorCompMedium ||
                     hiResMode == HiResMode::ColorComp4Bit;
    // `left` is the segment before the one being joined, `leftLeft` the one
    // before it and `leftCol0` where `left` starts: a segment one column wide
    // leaves column col - 2 to `leftLeft`, possibly in flight under the
    // switch at col - 1 (two switches one cycle apart, `JMP ($C056)`).
    Memory::DisplayState left{}, leftLeft{};
    int leftCol0 = 0;
    auto join = [&](const Memory::DisplayState& right, int col, int y0, int y1) {
        using namespace pom2::a2v;
        if (!lut || any560 || !col) return;
        if (left.mixedMode || right.mixedMode) y1 = std::min(y1, 160);
        const bool pageSeam = !left.textMode && !right.textMode && (left.hiRes || right.hiRes) &&
            !(left.hiRes && right.hiRes && videoHgrPage2(left) == videoHgrPage2(right));
        const auto* palette = compositePalette();
        const uint32_t lit = monitorLitColor();
        for (int y = y0; y < y1; ++y) {
            ShiftLoad l2{}, l1{}, r{};
            if (!singleResLoad(mem, left, y, col - 1, l1) || !singleResLoad(mem, right, y, col, r))
                continue;
            // rateChanges(), with the two loads already in hand.
            const bool flight = mem.isIIE() && l1.fast != r.fast;
            if (!flight && !pageSeam) continue;
            // Column col - 2 as it was sent: its own segment's, in flight
            // when that segment is `leftLeft` and the switch at col - 1
            // changed the rate (the decode reads its dots 7-13).
            const bool narrow = col >= 2 && leftCol0 == col - 1;
            const Memory::DisplayState& st2 = narrow ? leftLeft : left;
            uint64_t w2 = 0;
            if (col >= 2 && singleResLoad(mem, st2, y, col - 2, l2)) {
                ShiftLoad a{}, b{};
                w2 = narrow && rateChanges(mem, leftLeft, left, y, col - 1, a, b)
                         ? inFlightDots(l2, 0) : normalDots(l2, 0);
            }
            const uint64_t w1 = flight ? inFlightDots(l1, (w2 >> 13) & 1u)
                                       : normalDots(l1, (w2 >> 13) & 1u);
            const uint64_t dots = w2 | (w1 << 14) | (uint64_t(normalDots(r, (w1 >> 13) & 1u)) << 28);
            const int base = (col - 2) * 14;
            auto colour = [&](int x) {
                const int bit = x - base;
                if (hiResMode == HiResMode::ColorComp4Bit) {
                    const auto nib = (dots >> (bit - 1)) & 15;
                    return palette[rotl4b(unsigned(nib | (nib << 4)), x - 1)];
                }
                const int row = hiResMode == HiResMode::ColorCompMedium ? 1 : 0;
                return palette[rotl4b(kArtifactColorLut[row][(dots >> (bit - 3)) & 127], x)];
            };
            // A TEXT side keeps its crisp monochrome dots; the column in
            // flight is TEXT's when the switch left TEXT.
            const bool leftText = left.textMode || (left.mixedMode && y >= 160);
            const bool rightText = right.textMode || (right.mixedMode && y >= 160);
            const bool farText = narrow && (leftLeft.textMode || (leftLeft.mixedMode && y >= 160));
            const int xa = leftText ? col * 7
                         : flight   ? (farText ? (col - 1) * 7 : std::max(0, (col - 1) * 7 - 2))
                                    : col * 7 - 2;
            for (int x = xa; x < (rightText ? col * 7 : col * 7 + 2); ++x)
                frame[y * kWidth + x] = avgRgb(colour(2 * x), colour(2 * x + 1));
            if (leftText && flight)
                for (int x = (col - 1) * 7; x < col * 7; ++x) {
                    const int d = 2 * x - base;
                    frame[y * kWidth + x] = avgRgb((dots >> d) & 1 ? lit : 0xFF000000u,
                                                   (dots >> (d + 1)) & 1 ? lit : 0xFF000000u);
                }
        }
    };
    forEachBeamSegment(beamStart, std::move(events),
        mem.videoStandard(), startLatch,
        [&](const Memory::DisplayState& st, int y0, int y1, int col0, int col1,
            uint8_t latch) {
            bandLatch_ = latch;
            renderInternalSegment(mem, st, y0, y1, col0, col1);
            join(st, col0, y0, y1);
            leftLeft = left;
            left = st;
            leftCol0 = col0;
            bandLatch_ = -1;
        }, bandHook());
    force560_ = false;
}

