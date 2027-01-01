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

// Software framebuffer for the Apple II video subsystem. Renders into an
// RGBA buffer that the UI uploads as an OpenGL texture each frame. Three
// modes follow the soft-switch state held by Memory:
//   - Text  (40×24, char ROM glyphs, normal / inverse / flashing)
//   - Lo-res (40×48, 16 colours, same screen memory as text)
//   - Hi-res (280×192, a linearised 560-sub-pixel bit stream decoded as the
//             HiResMode below says — MSB-driven half-dot delay applied at
//             the stream level so byte-boundary fringing emerges naturally)
// Mixed mode shows lo-res or hi-res in the top 160 lines and four text rows
// below.
//
// IIe extension. When 80COL + TEXT are on the renderer emits at the native
// 80-col resolution (560×192) by interleaving aux RAM (even columns) and
// main RAM (odd columns) text bytes. Mixed-mode bottom-4-rows-text follows
// the same path, with the top 20 HGR rows horizontally doubled into the
// 560-wide buffer. width()/height() reflect whichever buffer is live.
//
// The display owns no GL state — the MainWindow uploads `pixels()` to a
// texture it manages. Keep this class GL-free: unit tests and a WASM build
// use the exact same renderer.

#ifndef POM2_APPLE2_DISPLAY_H
#define POM2_APPLE2_DISPLAY_H

#include "BurstMonitor.h"
#include "CardVideoSource.h"
#include "LeChatMauveCard.h"
#include "Memory.h"
#include "MixedTextChoice.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

namespace pom2::a2v { struct ShiftLoad; }

class Apple2Display
{
public:
    // Address of the first byte of text/lo-res row `y` in the active page.
    // Public so the `text_screen_capture` test can assert that
    // `TextScreenCapture.cpp`'s copy of the interleave agrees with the
    // renderer's, the oracle for what is on screen.
    static uint16_t textRowAddress(int y, bool page2);

public:
    static constexpr int kWidth   = 280;
    static constexpr int kHeight  = 192;
    static constexpr int kWidth80 = 560;

    // Hi-res rendering style. ColorNTSC is the "real Apple II on a colour TV"
    // experience — bit-stream artifact colour with authentic byte-boundary
    // fringing. ChatMauveRGB is the French Péritel-RGB experience (clean
    // 16-color decode, two distinct grays, no fringing) — only available
    // when a LeChatMauveCard is plugged on the slot bus, and the card's
    // dhgrMode / hgrMode / textMode answers select what is drawn.
    // The three Mono variants render the same bit stream as luminance
    // through a phosphor tint: White is a reference monitor, Green is a
    // green look with an afterglow (the Monitor II's tube is P31, [B]; the
    // tint and decay painted are NOT P31's — the sourced values and the gap
    // are graded at kPhosphorGreen in Apple2Display.cpp), Amber's tint
    // and long afterglow are a chosen look too ([E], kPhosphorAmber).
    enum class HiResMode {
        // [D] MAME apple2video.cpp:417 composite_color_mode @ mame0289
        // (selection :545-561).
        ColorNTSC,              // MAME composite_color_mode=0, LUT row 0
        ColorCompMedium,        // MAME composite_color_mode=1, LUT row 1
                                //   (4n medium-color runs; uglier 40-col
                                //    text but cleaner mid-tones)
        ColorComp4Bit,          // MAME composite_color_mode=2, no artifact —
                                //   each 4-dot nibble maps directly to one
                                //   palette index. The sharp / hard-edge
                                //   variant.
        ChatMauveRGB,
        // True NTSC composite simulation à la OpenEmulator: the display
        // emits a 1-bit luminance bitstream at 14.318 MHz (560 samples ×
        // 192 lines) instead of pre-decoded RGB; MainWindow runs that
        // through a GLSL shader that demodulates Y/U/V on the subcarrier,
        // applies low-pass filtering (persistence, scanlines and barrel are CrtEffectStack's).
        // Falls back to ColorNTSC framebuffer when the signal can't be
        // produced (no GL context, shader failure; every Apple mode, lo-res included, makes a signal).
        ColorCompositeOE,
        // Same OpenEmulator composite demodulation, but run on the CPU into
        // the RGBA framebuffer: needs no GL shader, and lets users compare
        // the two. signalBuf is demodulated into frame80 and presented as a
        // normal framebuffer (the shared CrtEffectStack still applies while
        // the CRT effects are on). Same knobs as the GPU shader (hue,
        // chroma-bandwidth sharpness, PAL delay line, textSharp) via
        // setOeDemodParams — pinned pixel-identical by
        // oe_demod_gpu_cpu_parity.
        ColorCompositeOECpu,
        MonoWhite,
        MonoGreen,
        MonoAmber,
        // AppleWin-style NTSC: CPU-only cascaded-IIR composite signal
        // simulation + 4-phase × 12-bit-history LUTs ([4][4096], AppleWinNtsc.cpp g_hue*),
        // a port of AppleWin's NTSC.cpp ([D], parity with AppleWin, not a
        // monitor model). Distinct from MAME's static 7-bit-window LUT and
        // from OpenEmulator's full subcarrier shader — see DEV.md
        // § AppleWin NTSC (`ColorAppleWin`). Sub-modes: AppleWinSubMode.
        // Enum order does not matter: phosphorFor() (Apple2Display.cpp) picks
        // the mono tint by an explicit switch.
        ColorAppleWin,
    };

    // Variant selector for the ColorAppleWin path. Monitor and Tv are
    // AppleWin's VT_COLOR_MONITOR_NTSC and VT_COLOR_TV ([D] Video.h:21-24 @ d3c98bae).
    // Idealized is NOT AppleWin's VT_COLOR_IDEALIZED (a palette-cell renderer,
    // RGBMonitor.cpp): the name is kept for compatibility (settings, SDK,
    // libretro option values) and the mode is POM2's own.
    enum class AppleWinSubMode {
        Monitor,        // AppleWin's Color Monitor: luma y0, no line blend
        Tv,             // AppleWin's Color TV: comb luma y1 + 50 % blend
                        // with the line above
        Idealized,      // POM2's own saturated variant: the Monitor's luma
                        // y0 with the chroma ×1.6 (AppleWinNtsc.cpp
                        // kIdealChromaBoost)
    };

    Apple2Display();

    // Renders the current frame into the internal RGBA buffer based on
    // the soft-switch state read from `mem`. Frame-counter advances the
    // flash phase used by the text mode (textFlashPhase).
    void render(Memory& mem);
    /// The FLASH phase this display draws for `mem` now (true = the flashing
    /// codes shown inverted from their first phase). Static and pure: the
    /// Paint host's scratch display reads it off the LIVE machine so a text
    /// page it renders blinks in step with the screen.
    static bool textFlashPhase(const Memory& mem);
    /// -1 (default): the phase follows the rendered Memory's own clock.
    /// 0 / 1: forced — for a scratch Memory that is never clocked.
    void setFlashPhaseOverride(int phase) { flashOverride_ = phase < 0 ? -1 : (phase ? 1 : 0); }
    /// Whether `mem` is a machine whose colour the PAL //e's encoder makes
    /// (PalColourEncoder.h fittedTo). Static and pure, like textFlashPhase: a
    /// scratch display reads it off the LIVE machine.
    static bool palEncoderFor(const Memory& mem);
    /// -1 (default): the encoder follows the rendered Memory (palEncoderFor).
    /// 0 / 1: forced — for a scratch Memory that is not the machine (the
    /// Paint, Text and Page Inspector canvases on a PAL //e).
    void setPalEncoderOverride(int on) { palEncOverride_ = on < 0 ? -1 : (on ? 1 : 0); }

    /// Drops the static-text frame-skip key, forcing the next render() to
    /// repaint. The class's own framebuffer mutations already invalidate
    /// (`framebufferMutated()`): this is for OUTSIDE callers that reach past
    /// pixels(), and for `display_dirty_skip_test`'s forced-full-repaint
    /// reference display.
    void invalidateTextFrameCache() { framebufferMutated(); }

    // Runs what render() deferred: the OE-CPU composite demod and the
    // burst's per-pixel painting (paintPendingBurst — the stripes and
    // cross-colour of the LUT and AppleWin pipelines). Both read only
    // display-owned buffers, so call it AFTER releasing stateMutex (1-2 ms
    // each, which would stall the CPU worker every UI frame) and before
    // pixels(). No-op when nothing is pending.
    void finishPendingCpuDemod();

    // Lazily completes any deferred demod or burst painting, so a consumer
    // that does render() → pixels() (tests, screenshots) need not know about
    // the deferral. MainWindow has already called finishPendingCpuDemod().
    const uint32_t* pixels() const {
        const_cast<Apple2Display*>(this)->finishPendingCpuDemod();
        if (useCardPicture_) return frameCard_.data();
        if (leadFrame_) return const_cast<Apple2Display*>(this)->assembleLeadFrame();
        return useFrame80_ ? frame80.data() : frame.data();
    }

    /// Serializes the post-stateMutex demod/pixels phase between the UI
    /// thread and the AI control server's /screen handler. The demod runs
    /// OUTSIDE stateMutex, so this is the only lock over frame80, signalBuf,
    /// pendingCpuDemodRows_, pendingBurstPaint_ and burstJob_. Lock order:
    /// stateMutex → demodMutex, never nested the other way.
    std::mutex& demodMutex() { return demodMutex_; }
    int             width()  const
    {
        if (useCardPicture_) return cardPictureW_;
        if (leadFrame_) return kWidthLead;
        return useFrame80_ ? kWidth80 : kWidth;
    }
    /// 80-column text and the double-res modes start 7 periods of 14M left of
    /// the single-res ones on a //e (noteDoubleResRows, with the sources). A
    /// frame that shows both kinds of line is published 567 dots wide: its
    /// double-res lines from dot 0, the others from dot 7. Every other frame
    /// keeps its 280 or 560 dots.
    static constexpr int kLeadDots  = 7;
    static constexpr int kWidthLead = 560 + kLeadDots;
    /// The dot clock of a card's picture, 0 when it is not known or the
    /// picture is the Apple's (width() dots of a 560-dot 14.31818 MHz line).
    /// The 567-dot frame states its clock: it is a longer line, not finer dots.
    double cardDotClockHz() const
    { return useCardPicture_ ? cardDotHz_ : leadFrame_ ? 14318180.0 : 0.0; }
    /// 192 for every Apple picture; a card picture has its own height (the
    /// Videx Videoterm's is 216 — 24 rows of 9 rasters).
    int             height() const { return useCardPicture_ ? cardPictureH_ : kHeight; }
    /// True when the last render() presented a card's own picture (a Videx
    /// Videoterm's 80 columns, a VidHD's Super Hi-Res) instead of the
    /// Apple's video.
    bool            showingCardPicture() const { return useCardPicture_; }

    /// Raster position (visible scanline + 40-byte column index) of a CPU
    /// cycle within the current frame: where the beam was at a video
    /// soft-switch's `VideoEvent::emuCycle` (frameCycleToPos). Public and
    /// static for unit tests.
    struct RasterPos { int scanline; int byteCol; };
    /// The byte column (0-40) a soft-switch event takes effect FROM, by the
    /// painter's own rule — it differs by switch (TEXT, MIXED and ALTCHAR one
    /// column right of PAGE2, AN3 one left with 80COL off; Apple2Display_
    /// Beam.cpp). For inspectors that must print the number the picture
    /// shows. `eightyCol`: the 80COL switch as it stood at the event.
    static int eventByteColumn(const Memory::VideoEvent& event, VideoStandard standard,
                               bool eightyCol);
    static RasterPos frameCycleToPos(uint64_t emuCycle,
                                     VideoStandard std = VideoStandard::NTSC);

    /// Auxiliary 64 KB RAM pointer for IIe 80-column rendering. Set by
    /// MainWindow once the IIe ROM is detected and Memory::setIIEMode(true)
    /// has been called. Pointer is non-owning. May be nullptr; the 80-col
    /// path then falls back to reading main RAM in both halves of each pair
    /// (still produces 80 character cells, just without aux content).
    void setAuxMemory(const uint8_t* aux) { auxRam = aux; auxRamSource_ = aux; }

    /// Hi-res rendering mode. Switching modes resets the persistence buffer
    /// so an amber afterglow doesn't bleed into a freshly-selected green
    /// phosphor.
    void      setHiResMode(HiResMode m);
    /// `setHiResMode` under `demodMutex`: what every UI entry point must
    /// call once the AI server's /screen handler may be reading the signal
    /// buffers on its own thread (it holds only demodMutex there); the bare
    /// form clears them racing that reader. Never call with demodMutex held;
    /// stateMutex → demodMutex order: not under stateMutex either unless the
    /// caller already follows it.
    void      setHiResModeSynced(HiResMode m)
    {
        std::lock_guard<std::mutex> lk(demodMutex_);
        setHiResMode(m);
    }
    /// The mode the user chose — never the one a card imposes on a frame.
    /// `CardModeScope` swaps `hiResMode` for the length of one render, which
    /// may run on the AI server's thread while the UI reads this every frame
    /// unlocked; reading `hiResMode` there could save a card's MonoWhite as
    /// the user's mode.
    HiResMode getHiResMode() const { return userHiResMode_.load(std::memory_order_relaxed); }
    /// The selected mode is a composite COLOUR pipeline: one whose picture
    /// carries a colour burst, so the monitor's burst rules and the PAL
    /// monitor settings (BurstMonitor.h) can shape it. The same split as
    /// `computeBurstResponse` (Apple2Display_Burst.cpp: its `lut` and
    /// `signalPipe` sets) — keep the two in step. Monochrome and RGB modes
    /// carry no burst — except the RGB mode with no RGB card plugged, which
    /// paints composite (chatMauveActive below). It answers for the USER's
    /// mode (getHiResMode, which says why): the CRT panel calls it unlocked.
    bool compositeColourPipeline() const
    {
        const HiResMode m = getHiResMode();
        return (m == HiResMode::ChatMauveRGB && chatMauve == nullptr) ||
               m == HiResMode::ColorNTSC ||
               m == HiResMode::ColorCompMedium ||
               m == HiResMode::ColorComp4Bit ||
               m == HiResMode::ColorCompositeOE ||
               m == HiResMode::ColorCompositeOECpu ||
               m == HiResMode::ColorAppleWin;
    }
    /// The mode's stable name: the `hi_res_mode` setting, and what a bug
    /// report names (an enum index changes meaning when the enum is reordered).
    static const char* hiResModeName(HiResMode m)
    {
        switch (m) {
            case HiResMode::ColorNTSC:           return "ColorNTSC";
            case HiResMode::ColorCompMedium:     return "ColorCompMedium";
            case HiResMode::ColorComp4Bit:       return "ColorComp4Bit";
            case HiResMode::ChatMauveRGB:        return "ChatMauveRGB";
            case HiResMode::ColorCompositeOE:    return "ColorCompositeOE";
            case HiResMode::ColorCompositeOECpu: return "ColorCompositeOECpu";
            case HiResMode::MonoWhite:           return "MonoWhite";
            case HiResMode::MonoGreen:           return "MonoGreen";
            case HiResMode::MonoAmber:           return "MonoAmber";
            case HiResMode::ColorAppleWin:       return "ColorAppleWin";
        }
        return "ColorNTSC";
    }

    /// What a PROFILE SWITCH does to the render path, and what it has to
    /// remember to undo it. Pure, so a test can reach the decision.
    ///
    /// A profile that SHIPS an on-board Le Chat Mauve (the //c PAL's soldered
    /// Adaptateur IIc) must come up in its RGB mode, and the user's pipeline
    /// must come back on the way out: the live mode is persisted at quit, so
    /// otherwise one visit to the //c PAL rewrites `hi_res_mode` for good
    /// (the fresh-install map also puts `chatmauve` in slot 7, so the //e
    /// would keep rendering RGB). A profile switch is a MACHINE change; the
    /// colour pipeline is a render-path choice the machine never sees
    /// (`MainWindow_Abstraction.cpp`, the CompositeVideo toggle).
    ///
    /// `remembered` travels across calls: absent means "RGB is the user's own
    /// choice, leave it alone", which is why a Display-menu pick of RGB on a //e
    /// survives a profile switch untouched.
    struct ProfileModeSwitch {
        HiResMode mode;             ///< what the display should show now
        bool      hasRemembered;    ///< whether `remembered` is meaningful
        HiResMode remembered;       ///< the mode to restore on the way out
    };
    static ProfileModeSwitch modeForProfileSwitch(HiResMode current,
                                                  bool builtinRgb,
                                                  bool hasRemembered,
                                                  HiResMode remembered);

    /// Demod-stage knobs for the OE composite CPU path — the same subset the
    /// GPU shader consumes (NtscPostProcessor uHue / uSharpness / uPalMode +
    /// the textSharp bypass). MainWindow mirrors the live NtscParams here
    /// every frame so ColorCompositeOECpu (and the OE-GPU mixed-frame CPU
    /// demod) track the CRT-Settings sliders like the GPU shader. Defaults
    /// are the shader's neutral values, for headless consumers that never
    /// call setOeDemodParams.
    struct OeDemodParams {
        float hue       = 0.0f;   // -0.5..+0.5 → ±π/2 U/V rotation (hue·π)
        float sharpness = 0.5f;   // 0.5 = neutral OE 0.6 MHz chroma kernel
        bool  palMode   = false;  // PAL delay line: chroma averaged with the line before
        bool  textSharp = true;   // true = crisp framebuffer TEXT (no demod)
        pom2::MixedText mixedText = pom2::MixedText::PipelineDefault;   // the MIXED band's text (NtscParams)
    };
    void setOeDemodParams(const OeDemodParams& p) { oeDemod_ = p; }
    /// The controller's run state, told by the host each render. A RUNNING
    /// machine is never "idle" even when the cycle counter has not moved: the
    /// worker runs a frame's budget in a few ms and sleeps to the next tick,
    /// so many renders land inside a sleep (60 Hz, more so 120/144 Hz), and
    /// inferring "stopped" would paint them from live RAM instead of
    /// beam-time RAM: a flicker. Default false: a host that never says keeps
    /// the inference from the counter (tests, the SDK).
    void setMachineRunning(bool running) { machineRunning_ = running; }
    const OeDemodParams& getOeDemodParams() const { return oeDemod_; }
    /// The PAL //e's colour encoder as the GPU shader takes it (uu, uv, vu,
    /// vv of palenc::ChromaMatrix): true, with `m` filled, when the last
    /// render() was of a PAL //e; false (identity) otherwise. Read under
    /// demodMutex, like signal().
    bool palEncoderMatrix(float m[4]) const;
    /// The same yes/no for a thread that holds no lock (the CRT panel): the
    /// last render() was of a PAL //e. Atomic — render() also runs on the AI
    /// server's thread.
    bool palEncoderActive() const { return palEncoderActive_.load(); }

    /// Which board's colour-burst gate (ColourBurst.h BurstRules): the //e's
    /// (also the //c's and a Revision 7+ ][+), a ][ before Revision 7, or a
    /// Revision 0 ][ with no killer. Set by the profile switch; atomic
    /// because the AI server's /screen renders on its own thread.
    enum class BurstBoard : std::uint8_t { IIe = 0, IIPreRev7 = 1, IIRev0 = 2 };
    void setBurstBoard(BurstBoard b) { burstBoard_.store(static_cast<std::uint8_t>(b)); }
    /// Which PAL monitor answers the colour burst (BurstMonitor.h
    /// pom2::PalMonitor, as its integer: 0 the JVC TM-1010PN, 1 the Philips
    /// CM8802). A PAL //e only; atomic for the same reason.
    void setPalMonitor(int m) { palMonitor_.store(static_cast<std::uint8_t>(m == 1 ? 1 : 0)); }
    int  palMonitor() const { return palMonitor_.load(); }
    /// How much cross-colour a PAL //e line shows when the Apple's luminance
    /// trap is out (BurstMonitor.h palCrossColour): 0 none, 0.5 the model's
    /// own figure, up to 1. The CRT panel's knob; atomic like the above.
    void  setCrossColour(float a)
    {
        // `!(a >= 0)` also takes a NaN (a hand-edited setting, a typed value).
        crossColour_.store(!(a >= 0.0f) ? 0.0f : (a > 1.0f ? 1.0f : a));
    }
    float crossColour() const { return crossColour_.load(); }
    /// The monitor's answer (BurstMonitor.h pom2::LineChroma) for each
    /// visible line's graphics dots — in the last render() that COMPUTED
    /// them: 0 on the common frame, with no TEXT or MIXED edge and TEXT off,
    /// where the burst code returns at once (lineColsValid_). For tests and
    /// inspectors; Apple2Display_Burst.cpp.
    std::uint8_t lineChroma(int y) const
    { return (y >= 0 && y < kHeight) ? lineChroma_[static_cast<std::size_t>(y)] : 0; }
    /// What the burst code decided for the last render(): each line's burst
    /// and the monitor's answer, with the renderer's own inputs (BurstMonitor.h
    /// § What the renderer decided). Read under stateMutex — render() writes it
    /// there. The Beam Inspector's burst readout and strip.
    const pom2::BurstReport& burstReport() const { return burstReport_; }

    /// Display state consumed by the most recent render() — the *published*
    /// frame's soft-switch snapshot, captured under the caller's stateMutex.
    /// MainWindow's present-path decisions (sharp-text bypass, demod routing)
    /// read this instead of re-polling Memory::getDisplayState(), which the
    /// CPU worker may have advanced past the rendered frame in the meantime
    /// (a text↔graphics switch in that window flashed one LUT-fallback frame).
    const Memory::DisplayState& lastRenderState() const { return lastRenderState_; }

    /// Capture helper for the ColorCompositeOE (GPU) mode: schedules the CPU
    /// demod of signalBuf into frame80 so pixels() returns the composite
    /// image the shader shows on screen instead of the LUT fallback
    /// framebuffer (AI /screen, headless captures). Call after render(); the
    /// demod runs lazily in pixels() / finishPendingCpuDemod(). No-op unless
    /// the last render() produced a signal that the GPU path would demodulate
    /// (mixed and sharp-text frames already present the framebuffer). It drops
    /// the static-text skip key, so the next render() rebuilds the on-screen
    /// image.
    void demodCompositeForCapture();

    /// AppleWin sub-mode selector. Only consulted when hiResMode ==
    /// ColorAppleWin; ignored otherwise. The TV's line blend has no history
    /// (it blends lines of one frame), and the static-text skip keys on the
    /// sub-mode (TextFrameKey::appleWinSub), so a switch takes effect at the
    /// next render.
    void            setAppleWinSubMode(AppleWinSubMode m);
    AppleWinSubMode getAppleWinSubMode() const { return appleWinSubMode; }

    /// Le Chat Mauve / Video-7 RGB card. When non-null AND its render mode
    /// is anything other than NTSC-passthrough, the hi-res renderer takes
    /// the clean-RGB path: 4-bit-window palette decode (no artifact LUT,
    /// no inter-byte fringing; in hi-res the $5/$A patterns are colours,
    /// not greys — the two distinct greys are the lo-res/DHGR palette's).
    /// The pointer is non-owning; the card lifetime is managed by the
    /// SlotBus that holds it.
    void setChatMauveCard(LeChatMauveCard* c) { chatMauve = c; }

    /// A card with its own picture (CardVideoSource.h): the Videx Videoterm
    /// on a ][ / ][+, the VidHD on a //e — never both, the Videoterm is
    /// dropped from every //e-class plan and the VidHD from every other one.
    /// When non-null and the card's rule holds for the published frame
    /// (TEXT + AN0 for the Videoterm, NEWVIDEO SHR for the VidHD), render()
    /// presents the card's picture, at the card's own geometry, instead of
    /// the Apple's. Non-owning, like the Chat Mauve pointer; MainWindow
    /// clears it before a slot rebuild.
    void setCardVideoSource(pom2::CardVideoSource* c)
    {
        cardVideo_ = c;
        // No source, no alternate — and a card is never both.
        if (!c || c == cardVideoAlt_) cardVideoAlt_ = nullptr;
        cardOnScreen_ = nullptr;
        framebufferMutated();
    }
    pom2::CardVideoSource* cardVideoSource() const { return cardVideo_; }
    /// A SECOND card that can take the monitor by a rule of its own (an
    /// UltraTerm beside a VidHD, a Videoterm beside an UltraTerm). Each frame
    /// the monitor goes to the card that is ASSERTING its picture
    /// (cardVideoFor). Non-owning; cleared with the source, and ignored
    /// without one.
    void setCardVideoAlternate(pom2::CardVideoSource* c)
    {
        cardVideoAlt_ = (c && c != cardVideo_) ? c : nullptr;
        framebufferMutated();
    }
    pom2::CardVideoSource* cardVideoAlternate() const { return cardVideoAlt_; }
    /// The card the monitor listens to for a frame with these switches: the
    /// alternate when its rule holds and the source's does not, the source
    /// otherwise — so a tie, and a frame nobody asserts, keep the order
    /// preferScreenSource chose. Null with no card.
    pom2::CardVideoSource* cardVideoFor(bool textMode, bool an0) const
    {
        if (cardVideo_ && cardVideoAlt_ && !cardVideo_->ownsScreen(textMode, an0) &&
            cardVideoAlt_->ownsScreen(textMode, an0))
            return cardVideoAlt_;
        return cardVideo_;
    }
    /// The card whose picture the last render() put on the monitor, null
    /// when that frame was the Apple's. Written and read under stateMutex
    /// (the Card Monitor panel shows the OTHER card of a pair).
    const pom2::CardVideoSource* cardVideoOnScreen() const { return cardOnScreen_; }
    /// The border from the cards: the source's answer, the alternate's when
    /// the source has none (a VidHD's $C034 beside an UltraTerm, whichever of
    /// the two holds the higher slot).
    uint32_t cardBorderNow() const
    {
        if (cardMonitor_ == CardMonitor::Apple) return 0;   // the Apple's own video
        const uint32_t b = cardVideo_ ? cardVideo_->borderColour() : 0;
        return (b || !cardVideoAlt_) ? b : cardVideoAlt_->borderColour();
    }
    /// What reaches the monitor when a card has its own picture. `Auto` is
    /// the card's rule (the Videoterm's Soft Video Switch: TEXT + AN0, [B] manual § 6 p. 6-6);
    /// `Apple` and `Card` hold the monitor on one source, as a manual
    /// switch or a second monitor would — for software that leaves the
    /// 80 columns without turning AN0 off (Merlin's VID 0). sbabcoc's
    /// ReplicApple2Plus offers the same positions.
    enum class CardMonitor : uint8_t { Auto = 0, Apple = 1, Card = 2 };
    void setCardMonitor(CardMonitor m) { cardMonitor_ = m; framebufferMutated(); }
    CardMonitor cardMonitor() const { return cardMonitor_; }
    /// The card's picture is on the monitor this frame. Under `Card` only
    /// while the card has one (`hasOwnPictureNow`): a VidHD with Super
    /// Hi-Res off shows the Apple's modes as it draws them (CardModeScope),
    /// not aux RAM read as SHR.
    bool cardOwnsMonitor(bool textMode, bool an0) const
    {
        if (!cardVideo_ || cardMonitor_ == CardMonitor::Apple) return false;
        const pom2::CardVideoSource* const src = cardVideoFor(textMode, an0);
        return (cardMonitor_ == CardMonitor::Card && src->hasOwnPictureNow()) ||
               src->ownsScreen(textMode, an0);
    }
    /// The card's border colour (a VidHD's $C034) as of the last render(),
    /// 0xAABBGGRR, 0 = none. Latched under stateMutex by whichever render()
    /// ran last (the UI's or the AI server's /screen), atomic so the screen
    /// window can paint it without the lock; a monochrome monitor shows none.
    uint32_t cardBorderColour() const
    { return cardBorder_.load(std::memory_order_relaxed); }
    /// The card's border LINE BY LINE as of the last render() (a VidHD
    /// follows $C034 along the beam), with its thickness: `rows` lines (192
    /// for the Apple's picture, 200 for the card's), the colour above and
    /// below the picture, 0xAABBGGRR, 0 = no border on that line. `any`
    /// false = no border at all. Copied out under its own small lock, so the
    /// screen window paints it without stateMutex.
    struct CardBorderRows {
        bool any = false;
        int rows = 0;
        uint32_t top = 0, bottom = 0;
        std::array<uint32_t, 200> line{};
        pom2::CardVideoSource::BorderGeometry geometry{};
    };
    CardBorderRows cardBorderRows() const
    { std::lock_guard<std::mutex> lk(cardBorderRowsMutex_); return cardBorderRows_; }

    /// Composite signal buffer: 8-bit per-sample luminance at 14.318 MHz
    /// (560 samples per scanline, 192 scanlines, each byte 0 or 255). For
    /// ColorCompositeOE, MainWindow uploads it as an R8 texture to a GLSL
    /// shader that demodulates the NTSC subcarrier. render() fills it when
    /// ColorCompositeOE, ColorCompositeOECpu or ColorAppleWin is selected,
    /// for every Apple II video mode (lo-res emits each 4-bit colour nibble as
    /// its repeating 4×-fsc bit pattern: paintLoRes40 for GR,
    /// paintLoResDouble for DLGR).
    static constexpr int kSignalWidth  = kWidth80;   // 560
    static constexpr int kSignalHeight = kHeight;    // 192
    const uint8_t* signal() const { return signalBuf.data(); }
    int signalWidth () const { return kSignalWidth;  }
    int signalHeight() const { return kSignalHeight; }
    /// True when the last render() filled signalBuf with a valid composite
    /// waveform: always in ColorCompositeOE, ColorCompositeOECpu and
    /// ColorAppleWin, except on a frame that shows a card's own picture.
    /// False for every other hi-res mode.
    bool signalProduced() const { return signalProducedFlag; }
    /// NTSC subcarrier phase offset (0 = HGR/text, 1 = DHGR) applied by
    /// OE CPU/GPU demod and ColorAppleWin. Inferred from [B] Sather, Understanding the
    /// Apple IIe, p. 8-26 (page image): double-res starts 1/2 us, 7 periods of 14M,
    /// earlier, and -7 = +1 mod 4; Table 8.11 p. 8-31 agrees. [D] MAME's `x + is_80_column`
    /// (apple2video.cpp:517, :561 @ mame0289).
    int signalPhaseOffset() const { return signalPhaseOffset_; }
    int signalPhaseAt(int y) const { return (y >= 0 && y < 192) ? signalPhaseRow_[static_cast<std::size_t>(y)] : signalPhaseOffset_; }
    /// True when mixed-mode composite output was assembled in frame80
    /// (demod top + crisp text band) — MainWindow should present
    /// screenTexture instead of the GPU demod texture.
    bool mixedCompositeUsesFramebuffer() const { return mixedCompositeUsesFb_; }

private:
    std::mutex demodMutex_;          // see demodMutex()
    std::vector<uint32_t> frame;     // kWidth   * kHeight RGBA pixels
    std::vector<uint32_t> frame80;   // kWidth80 * kHeight RGBA: native 560-dot paths
    // Which buffer pixels()/width() publish. Write it ONLY through
    // setUseFrame80() / scheduleCpuDemodInto80(): flipping the published
    // buffer is a framebuffer mutation, and the static-text skip is only
    // sound while every such mutation announces itself.
    bool useFrame80_    = false;     // true when the current picture is 560 dots wide
    // A card's own picture (Videx Videoterm) is published instead of either
    // Apple buffer. Cleared by setUseFrame80() / scheduleCpuDemodInto80(), the
    // two doors every Apple frame goes through, and set only by
    // renderCardPicture().
    bool useCardPicture_ = false;
    std::vector<uint32_t> frameCard_;   // cardPictureW_ × cardPictureH_
    int  cardPictureW_ = 0;
    double cardDotHz_ = 0.0;            // its dot clock (CardVideoSource::dotClockHz)
    int  cardPictureH_ = 0;
    pom2::CardVideoSource* cardVideo_ = nullptr;   // non-owning, owned by SlotBus
    pom2::CardVideoSource* cardVideoAlt_ = nullptr;   // the second taker, same ownership
    const pom2::CardVideoSource* cardOnScreen_ = nullptr;   // cardVideoOnScreen()
    const pom2::CardVideoSource* paintedCardSource_ = nullptr;  // the last render()'s: the $C06E hold needs a frame of it
    std::array<uint64_t, 2> paintedCardEpochs_{};   // …of the same pictureEpoch(), its alternate's too
    CardMonitor cardMonitor_ = CardMonitor::Auto;
    std::atomic<uint32_t> cardBorder_{0};                     // cardBorderColour()
    mutable std::mutex cardBorderRowsMutex_;                  // cardBorderRows()
    CardBorderRows cardBorderRows_;
    // A card's rules for the Apple's own modes (CardVideoSource::AppleModeRules),
    // in force for the frame render() is painting (CardModeScope).
    const uint32_t* cardLoResPalette_ = nullptr;   // compositePalette()
    bool monoForcedByCard_ = false;                // the text tint still applies
    bool cardCrispBand_    = false;                // the MIXED band stays crisp
    bool cardDrawsApple_   = false;                // the card draws the Apple's modes itself
    /// The frame a card's beam record is read at: the published frame's
    /// start, or "now" on a stopped machine (the same reason as
    /// applyIdleSwitchOverride: a stopped machine publishes nothing).
    uint64_t cardFrameStart(const Memory& mem) const
    {
        return cpuIdle_ ? pom2::CardVideoSource::kLatestFrame : mem.videoPublishedFrameStart();
    }
    /// The card's text colours for `line` of the frame being painted: the
    /// source's answer, the alternate's when the source has none (a VidHD's
    /// $C022 beside an UltraTerm, whichever of the two holds the higher slot).
    bool cardTextColoursAt(uint64_t frameStart, int line, uint32_t& fg, uint32_t& bg) const
    {
        if (cardMonitor_ == CardMonitor::Apple) return false;
        return (cardVideo_ && cardVideo_->textColoursAt(frameStart, line, fg, bg)) ||
               (cardVideoAlt_ && cardVideoAlt_->textColoursAt(frameStart, line, fg, bg));
    }
    bool frameHasCardTextTint(const Memory& mem, int firstLine = 0) const
    {
        if (!cardVideo_) return false;
        const uint64_t at = cardFrameStart(mem);
        uint32_t fg = 0, bg = 0;
        for (int y = firstLine; y < kHeight; ++y)
            if (cardTextColoursAt(at, y, fg, bg)) return true;
        return false;
    }
    /// One number for every line's text colours this frame (the static-text
    /// skip keys on it: a $C022 store moves neither video RAM nor a switch).
    uint64_t cardTintSignature(const Memory& mem) const
    {
        if (!cardVideo_) return 0;
        const uint64_t at = cardFrameStart(mem);
        uint64_t h = 1469598103934665603ull;   // FNV-1a over the 192 pairs
        for (int y = 0; y < kHeight; ++y) {
            uint32_t fg = 0, bg = 0;
            const uint64_t v = cardTextColoursAt(at, y, fg, bg)
                ? ((uint64_t{fg} << 32) | bg) : 0;
            h = (h ^ v) * 1099511628211ull;
        }
        return h;
    }
    /// The border rows of this frame, from the card on the monitor (render()).
    void publishCardBorderRows(const Memory& mem, bool cardPicture)
    {
        CardBorderRows r;
        const pom2::CardVideoSource* src = cardVideo_;
        if (src && !isMonochrome() && cardMonitor_ != CardMonitor::Apple) {
            const pom2::CardVideoSource* borderSource = nullptr;
            const uint64_t at = cardFrameStart(mem);
            r.rows = cardPicture ? 200 : kHeight;
            for (int y = 0; y < r.rows; ++y) {
                uint32_t b = src->borderColourAt(at, y);
                if (b) {
                    borderSource = src;
                } else if (cardVideoAlt_) {
                    b = cardVideoAlt_->borderColourAt(at, y);
                    if (b && !borderSource) borderSource = cardVideoAlt_;
                }
                r.line[static_cast<std::size_t>(y)] = b;
            }
            r.any = borderSource != nullptr;
            if (borderSource) r.geometry = borderSource->borderGeometry(cardPicture);
            r.top = r.line[0];
            r.bottom = r.line[static_cast<std::size_t>(r.rows - 1)];
        }
        std::lock_guard<std::mutex> lk(cardBorderRowsMutex_);
        cardBorderRows_ = r;
    }
    /// For one frame, the card's rules for the Apple's own modes: a grey or
    /// monochrome picture (the frame drawn as MonoWhite), lo-res in the
    /// card's palette (as a colour-table mode, so the palette reaches it),
    /// a crisp MIXED band. Undone when the frame is painted. Nothing at all
    /// without a card, or with the monitor held on the Apple's video.
    struct CardModeScope {
        Apple2Display& d;
        HiResMode saved;
        CardModeScope(Apple2Display& disp, const Memory& mem,
                      const std::vector<Memory::VideoEvent>& events)
            : d(disp), saved(disp.hiResMode)
        {
            if (!d.cardVideo_ || d.cardMonitor_ == CardMonitor::Apple) return;
            pom2::CardVideoSource::AppleModeRules r = d.cardVideo_->appleModeRules();
            if (d.cardVideoAlt_) {
                const auto a = d.cardVideoAlt_->appleModeRules();
                r.grey = r.grey || a.grey;
                r.monoHiRes = r.monoHiRes || a.monoHiRes;
                r.monoDouble = r.monoDouble || a.monoDouble;
                r.crispMixedText = r.crispMixedText || a.crispMixedText;
                r.drawsAppleModes = r.drawsAppleModes || a.drawsAppleModes;
                if (!r.loResPalette) r.loResPalette = a.loResPalette;
            }
            d.cardCrispBand_ = r.crispMixedText;
            d.cardDrawsApple_ = r.drawsAppleModes;
            if (d.isMonochrome() || d.chatMauveActive()) return;   // the user's monitor / RGB card
            // What the frame shows, from its first state through every switch.
            bool hgr = false, dhgr = false, lores = false;
            Memory::DisplayState st = (!events.empty() || d.frameCounter > 0)
                ? mem.getDisplayStateAtFrameStart() : mem.getDisplayState();
            const auto note = [&](const Memory::DisplayState& s) {
                if (s.textMode) return;
                const bool dbl = mem.isIIE() && s.eightyCol && s.dhgr;
                if (!s.hiRes) lores = true;
                else if (dbl) dhgr = true;
                else hgr = true;
            };
            note(st);
            for (const auto& e : events)
                if (e.scanline < kHeight) { Memory::foldVideoEvent(st, e.kind, e.value); note(st); }
            if (r.grey || (r.monoHiRes && hgr) || (r.monoDouble && dhgr)) {
                d.hiResMode = HiResMode::MonoWhite;
                d.monoForcedByCard_ = true;
            } else if (r.loResPalette && lores) {
                const bool table = d.hiResMode == HiResMode::ColorNTSC ||
                                   d.hiResMode == HiResMode::ColorCompMedium ||
                                   d.hiResMode == HiResMode::ColorComp4Bit;
                if (!table) d.hiResMode = HiResMode::ColorComp4Bit;
                d.cardLoResPalette_ = r.loResPalette;
            }
        }
        ~CardModeScope()
        {
            d.hiResMode = saved;
            d.cardLoResPalette_ = nullptr;
            d.monoForcedByCard_ = false;
            d.cardCrispBand_ = false;
            d.cardDrawsApple_ = false;
        }
        CardModeScope(const CardModeScope&) = delete;
        CardModeScope& operator=(const CardModeScope&) = delete;
    };
    uint32_t monitorLitColor() const;   // the Apple text painters' lit colour
    /// Paints the card's picture and publishes it when the card's rule holds
    /// for `state` (TEXT + AN0 for the Videoterm, SHR for the VidHD).
    /// Defined here rather than in Apple2Display.cpp to keep that file under
    /// its size budget.
    ///
    /// A card frame produces nothing of the Apple's video: no composite
    /// waveform (signalProduced() false, so every present path — OE GPU,
    /// OE CPU, AppleWin — shows this framebuffer), no mixed band, no deferred
    /// demod. It publishes no static-text key either (nextTextFrameKey_ stays
    /// invalid), so the next Apple frame always repaints whichever way AN0 or
    /// TEXT moved. The lit colour is the text painters', so a green or amber
    /// monitor shows the 80 columns in its phosphor. Returns false when the
    /// rule does not hold, after taking the card's buffer off the screen.
    bool renderCardPicture(Memory& mem, const Memory::DisplayState& state)
    {
        // With two cards, the one asserting its picture THIS frame; under
        // "Card video" with neither asserting, the source, as before.
        const pom2::CardVideoSource* const src = cardVideoFor(state.textMode, state.an0);
        if (!cardOwnsMonitor(state.textMode, state.an0) ||
            src->pictureWidth() <= 0 || src->pictureHeight() <= 0) {
            cardOnScreen_ = nullptr;
            if (useCardPicture_) { useCardPicture_ = false; framebufferMutated(); }
            return false;
        }
        cardOnScreen_ = src;
        cardPictureW_ = src->pictureWidth();
        cardDotHz_ = src->dotClockHz();
        cardPictureH_ = src->pictureHeight();
        frameCard_.resize(static_cast<std::size_t>(cardPictureW_) *
                          static_cast<std::size_t>(cardPictureH_));
        src->paintPicture(frameCard_.data(), monitorLitColor(), 0xFF000000u,
                          mem.videoNow(),
                          pom2VideoTiming(mem.videoStandard()).cpuClockHz);
        useCardPicture_ = true;
        framebufferMutated();
        signalProducedFlag    = false;
        mixedBandLeftBlack_   = false;
        mixedCompositeUsesFb_ = false;
        pendingCpuDemodRows_  = 0;
        pendingBurstPaint_    = false;
        return true;
    }
    const uint8_t* auxRam = nullptr; // IIe auxiliary RAM (non-owning)
    /// What setAuxMemory() was handed. When it is the rendered Memory's own
    /// aux (`auxData()`), render() swaps in `videoAuxData()` for the frame:
    /// the scanner reads RamWorks bank 0, not the CPU's bank, and that
    /// pointer moves on a bank switch.
    const uint8_t* auxRamSource_ = nullptr;
    HiResMode hiResMode = HiResMode::ColorNTSC;   // what the painters use (CardModeScope)
    std::atomic<HiResMode> userHiResMode_{HiResMode::ColorNTSC};   // getHiResMode()
    AppleWinSubMode appleWinSubMode = AppleWinSubMode::Tv;
    LeChatMauveCard* chatMauve = nullptr;   // non-owning, owned by SlotBus
    // Native 560-dot monochrome graphics share one phosphor history.
    // One byte per dot (0..255); mode changes clear it.
    std::vector<uint8_t> persistenceL80;
    // OpenEmulator-style composite signal: one byte per 14.318 MHz sample
    // (0x00 = black, 0xFF = white). 560 samples × 192 lines = 107 520 bytes.
    // Filled by fillCompositeSignal (which says when); the shader path in
    // MainWindow only consumes it when `signalProducedFlag` is true.
    std::vector<uint8_t> signalBuf;
    bool signalProducedFlag = false;
    int  signalPhaseOffset_ = 0;
    // The same, per scanline: a frame that switches HGR <-> DHGR (or 40 <->
    // 80 columns) mid-picture demodulates each band with its own phase, as
    // [D] MAME's per-line render_line (apple2video.cpp:520 @ mame0289) does.
    // signalPhaseOffset_ is the last band's,
    // for the GPU shader's single uniform; a non-uniform frame goes to the
    // CPU demod instead (DISPLAY-004).
    std::array<std::uint8_t, 192> signalPhaseRow_{};
    bool signalPhaseUniform_ = true;
    void setSignalPhase(int phase, int scanY0, int scanY1)
    {
        signalPhaseOffset_ = phase;
        for (int y = std::max(scanY0, 0); y < std::min(scanY1, 192); ++y)
            signalPhaseRow_[static_cast<std::size_t>(y)] = static_cast<std::uint8_t>(phase);
    }
    bool mixedCompositeUsesFb_ = false;
    // Set by fillCompositeSignal for every band that is mixed GRAPHICS and
    // reaches into scanlines [160,192): those rows are deliberately left
    // black in signalBuf for patchMixedTextBand to fill after demod. It is
    // the exact gate for that patch — the frame's final state is not (a
    // frame that leaves mixed mode inside the band ends non-mixed and still
    // has blanked rows).
    bool mixedBandLeftBlack_ = false;
    OeDemodParams oeDemod_{};
    // ── Colour burst per scanline (Apple2Display_Burst.cpp; the silicon in
    //    ColourBurst.h, the monitor in BurstMonitor.h). Display-owned,
    //    computed in render() under the caller's lock, read by the deferred
    //    OE-CPU demod like signalBuf.
    std::array<std::uint8_t, kHeight>  lineChroma_{};    // pom2::LineChroma
    std::array<std::uint64_t, kHeight> lineGfxCols_{};   // graphics byte columns
    std::array<std::uint64_t, kHeight> lineBandCols_{};  // MIXED band's text byte columns
    bool lineColsValid_ = false;   // the two masks above were computed for this frame
    std::array<float, kHeight> demodUGain_{};            // OE demod, per row
    std::array<float, kHeight> demodVGain_{};
    std::array<float, kHeight> demodRel_{};              // the switch's sign per row, before the delay line
    std::array<std::uint64_t, kHeight> demodChromaCut_{};  // PAL text columns, per row
    std::array<std::uint8_t, kHeight> demodLumaWide_{};  // PAL trap out: no 3.56 notch
    std::array<float, kHeight> lineGain_{};              // the monitor's chroma gain
    std::array<float, kHeight> lineV_{};                 // its R-Y factor (delay line in)
    pom2::BurstReport burstReport_{};                    // burstReport()
    bool burstAllNormal_   = true;    // nothing below differs from colour as usual
    bool burstDemodTouched_ = false;  // some demod row is not (1, 1, no cut)
    bool mixedTextDots_    = false;   // NTSC rules, the band coloured (MixedTextChoice.h), no card text colours: its dots in the stream
    bool awBandDots_       = false;   // AppleWin, no card text colours: the band's dots in the stream, coloured or not
    bool awDecoded_        = false;   // this frame went through AppleWin's decoder (renderAppleWinFrame)
    std::atomic<std::uint8_t> burstBoard_{0};
    std::atomic<std::uint8_t> palMonitor_{0};   // pom2::PalMonitor
    std::atomic<float> crossColour_{0.5f};      // pom2::kCrossColourGain
    std::atomic<bool>  palEncoderActive_{false}; // palEncoder_, readable unlocked
    void computeBurstResponse(Memory& mem, const std::vector<Memory::VideoEvent>& events);
    /// Which byte columns of each line show graphics / the MIXED band's
    /// text, by the picture's own column rule (forEachBeamSegment).
    void lineColumns(const Memory::DisplayState& start, const std::vector<Memory::VideoEvent>& events,
                     VideoStandard vstd, std::array<std::uint64_t, kHeight>& gfx,
                     std::array<std::uint64_t, kHeight>& band) const;
    /// The AppleWin decode of this frame (Apple2Display_Burst.cpp): signalBuf
    /// into frame80 through AppleWinNtsc, each line's columns with no colour
    /// (the burst model's answer; every column when `fullText`) through its
    /// black-and-white table, then the band patch and a card's text tint.
    void renderAppleWinFrame(Memory& mem, const std::vector<Memory::VideoEvent>& events,
                             const Memory::DisplayState& state, bool fullText);
    void finishBurstFrame(Memory& mem, const std::vector<Memory::VideoEvent>& events,
                          const Memory::DisplayState& state);
    /// The LUT pipelines' MIXED band when its text is coloured
    /// (mixedTextDots_): the band's dot stream through the pipeline's own
    /// artifact table, as its graphics are (Apple2Display_Burst.cpp).
    void colourMixedBandFromTable(Memory& mem, const std::vector<Memory::VideoEvent>& events);
    /// The per-pixel half of finishBurstFrame, deferred like the OE-CPU demod
    /// (finishPendingCpuDemod runs it): reads display-owned buffers only.
    void paintPendingBurst();
    struct BurstPaintJob {
        std::array<std::uint64_t, kHeight> mono{}, scaled{};   // byte columns, per row
        std::array<std::uint8_t, kHeight>  stripes{};
        bool  palStd = false;
        float xcAmount = 0.0f, stripeScale = 1.0f;
        int   awRows = 0;      // rows [0, awRows) were painted by AppleWin's filter
    };
    BurstPaintJob burstJob_;
    bool pendingBurstPaint_ = false;
    Memory::DisplayState lastRenderState_{};

    // ── Stopped-machine soft switches ───────────────────────────────────
    // A stopped machine (breakpoint, single-step, pause) crosses no video-
    // frame boundary, so Memory's published DisplayState freezes while pokes
    // from the debugger, the AI control server or the paint editor still move
    // the live one. While `cpuIdle_` (no CPU cycles since the previous
    // render), the fields that differ from `liveStateAtRun_` (the live state
    // at the last render where the machine ran) are those pokes, and only
    // they are folded onto the published state (applyIdleSwitchOverride):
    // without it the screen shows the new CONTENT (RAM is read live) in the
    // OLD MODE. A beam-raced frozen frame keeps its per-band replay for the
    // fields nobody poked.
    //
    // A single Step burns 2-7 cycles and publishes NO frame, so the cycle
    // counter alone is not the gate: once idle we STAY idle until
    // `frameCounter` moves from `lastRenderFrame_` (its value at the previous
    // render), more than 8 cycles pass between two renders, or the host says
    // the machine runs (`machineRunning_`).
    // See docs/dev/display-beam-racing.md § Beam racing: replaying mid-frame soft switches and RAM writes.
    uint64_t lastRenderCycle_ = 0;
    uint32_t lastRenderFrame_ = 0;
    bool     renderedOnce_    = false;
    bool     cpuIdle_         = false;
    bool     machineRunning_  = false;   // setMachineRunning
    Memory::DisplayState liveStateAtRun_{};
    // Only allocated after beam racing starts. Compare live input bytes,
    // never the RAM temporarily rewound by BeamTimeRam. A pause preserves
    // the published picture; host edits and single steps use live RAM.
    std::vector<uint8_t> liveVideoRamAtRun_;
    bool idleVideoRamEdited_ = true;
    void updateIdleVideoRam(Memory& mem, bool cycleMoved);
    // Fold host switch edits onto `s`; true if any override was applied.
    bool applyIdleSwitchOverride(Memory::DisplayState& s, Memory& mem) const;

    // ── Static-text frame skip ──────────────────────────────────────────
    // Why: a Callgrind profile (2026-07-30) put ~30 % of POM2's total work in
    // the display, 98 % of it in text (renderText + glyphRows7, ~887 host
    // instructions per character cell, 960 cells a frame), mostly to redraw an
    // unchanged screen. See docs/dev/video-text-frame-skip.md § Static-text frame skip.
    //
    // Deliberately narrow, because the general case is not safe:
    //   * BEAM RACING — a frame with video events is painted as bands with
    //     different DisplayStates: never skipped (`render()` consults this
    //     only on the `events.empty()` branch).
    //   * PERSISTENCE — the graphics painters' phosphor rule
    //     (`max(target, prev x decay)` into persistenceL80) changes the output
    //     every frame from identical inputs. Only FULL-SCREEN TEXT is skipped;
    //     renderText/renderText80 write no persistence.
    //   * FLASH — `flashPhase_` (textFlashPhase) is part of the key. It counts
    //     emulated beam time: video frames on a //e (so PAL and NTSC each at
    //     their own rate), a 2.18 Hz 555 on a ][ / ][+.
    //
    // The key is a byte-exact copy of the source, not a hash: a memcmp of 4 KB
    // is ~200x cheaper than ~850 K instructions of glyph decoding and cannot
    // collide.
    //
    // The card fields are there because `Memory::DisplayState` is NOT the
    // whole picture: a Le Chat Mauve "Eve" has its own $C0B0-$C0BF registers,
    // which select the colour-TEXT renderer (and with it the 560-wide
    // frame80), reach the card through SlotBus::broadcastVideoSwitch and —
    // unlike $C05E/$C05F — push NO video event: right after `STA $C0B9` every
    // other term of the key agrees, and the skip would serve a stale screen at
    // the wrong geometry. That card is the //c PAL profile's built-in slot 7,
    // the French Touch / DIX target hardware.
    //
    // `textSharp` ("Crisp full-screen TEXT") is a host-side knob, invisible to
    // every other term like the colour mode: off, the OE-CPU path demodulates
    // full-screen TEXT (`oeDemodsText` in render()); on the OE-GPU path it
    // decides whether MainWindow presents this framebuffer at all.
    struct TextFrameKey {
        bool                 valid = false;
        Memory::DisplayState state{};        // POD of bools — compared wholesale
        bool                 iie = false;
        bool                 flashPhase = false;
        bool                 textSharp = true;
        pom2::MixedText      mixedText = pom2::MixedText::PipelineDefault;
        int                  hiResModeId = -1;
        const void*          charRom = nullptr;
        size_t               charRomSize = 0;
        const void*          chatMauve = nullptr;   // card identity (may be unplugged)
        int                  chatMauveState = -1;   // mode + Eve toggles
        uint64_t             cardTextColours = 0;   // a VidHD's $C022, 0 = none
        int                  appleWinSub = -1;      // ColorAppleWin's sub-mode (TV text is decoded)
        std::vector<uint8_t> vram;           // $0400-$0BFF, main + aux
    };
    // The key describes the pixels that are in the framebuffer RIGHT NOW, so
    // it is published (`commitTextFrameKey`) at the very END of render() and
    // torn down by every framebuffer mutation. Two slots, not one:
    //   * `textFrameKey_`      — what the framebuffer currently holds. Any
    //                            mutation clears it: render()'s own painters
    //                            (harmless, they are about to republish) or a
    //                            caller poking the buffer AFTER render()
    //                            returned (demodCompositeForCapture on the AI
    //                            /screen path).
    //   * `nextTextFrameKey_`  — this frame's candidate, filled by
    //                            staticTextFrameUnchanged() iff the frame is a
    //                            skippable full-screen text frame. Every other
    //                            frame (beam-raced, CPU demod, graphics) leaves
    //                            it invalid and so never enables a skip.
    TextFrameKey textFrameKey_;
    TextFrameKey nextTextFrameKey_;

    // Per-scanline decode cache for the NTSC-LUT hi-res path (renderHiRes).
    // The 280 output pixels of a row are a pure function of its 40 doubled
    // words (bit7Mask already folded in) and the decode flavour (`key` =
    // LUT row | square-filter); when both match the previous call the cached
    // pixels are copied instead of decoded. It caches INPUT → OUTPUT, never
    // "the framebuffer already holds this", so it is correct whoever else
    // painted the row since (mixed-mode text, column splits, a capture demod).
    // Without it renderHiRes was a third of the disk-boot profile on Lode
    // Runner's attract screen; a static row costs an 80-byte compare and a
    // 1 KB memcpy.
    struct HgrRowCache {
        uint16_t words[40];
        uint8_t  key   = 0;
        bool     valid = false;
        std::array<uint32_t, 280> out;
    };
    std::array<HgrRowCache, 192> hgrRowCache_{};
    // renderHiRes reads its rows from here while non-null (192 × 40 bytes):
    // the 7M LORES path hands it the bytes the shift register sees.
    const uint8_t* hgrRowsOverride_ = nullptr;
    // ][ / ][+ hi-res, left edge (_Beam.cpp): the dot a delayed first byte
    // extends, and the lines whose last HBL fetch was not in the mode of
    // their column 0 (0 = it was, 1 / 2 = that hi-res page, 3 = not hi-res).
    unsigned hblDot(const Memory& mem, const Memory::DisplayState& state, int y) const;
    void noteHblFetch(Memory& mem, const std::vector<Memory::VideoEvent>& events);
    // The 7-dot lead of the double-res lines (Apple2Display_Beam.cpp).
    void noteDoubleResRows(Memory& mem, const std::vector<Memory::VideoEvent>& events);
    const uint32_t* assembleLeadFrame();
    bool leadFrame_ = false;                  // this frame shows both kinds of line
    std::array<bool, 192> doubleResRow_{};
    std::vector<uint32_t> frameLead_;         // kWidthLead x kHeight, when leadFrame_
    std::array<uint8_t, 192> hblFetch_{};
    bool hblFetchNoted_ = false;
    std::array<uint8_t, 192 * 40> sevenMRows_{};
    /// Publishes this frame's candidate key. Called on every exit from
    /// render() (RAII), so an early return cannot leave a stale key.
    void commitTextFrameKey() {
        textFrameKey_ = std::move(nextTextFrameKey_);
        nextTextFrameKey_.valid = false;   // moved-from: `valid` was copied
    }
    /// Announces that the published framebuffer (its pixels, or which of the
    /// two buffers is published) no longer matches what render() last painted.
    /// EVERY such mutation must funnel through here — that is what the private
    /// `useFrame80_` name and the two helpers below enforce.
    void framebufferMutated() { textFrameKey_.valid = false; }
    void setUseFrame80(bool v)
    {
        useFrame80_ = v;
        useCardPicture_ = false;
        framebufferMutated();
    }
    /// Arms the deferred OE-CPU demod over rows [0, rows) and routes the UI to
    /// frame80 — the single door to `pendingCpuDemodRows_`, so a demod
    /// scheduled from outside render() (screen capture) can never be forgotten
    /// by the skip. The demod itself runs in finishPendingCpuDemod().
    void scheduleCpuDemodInto80(int rows) {
        useFrame80_          = true;
        useCardPicture_      = false;
        pendingCpuDemodRows_ = rows;
        framebufferMutated();
    }
    /// True when this frame's full-screen text is byte-identical to the one
    /// already in the framebuffer, so painting it again would be a no-op.
    /// Fills `nextTextFrameKey_` as a side effect.
    bool staticTextFrameUnchanged(Memory& mem, const Memory::DisplayState& state);
    static constexpr int kMixedTextFirstScanline = 160;

    /// Repaint the bottom text band of a mixed frame over a demodulated
    /// picture. `state` MUST be the published frame's state (render()'s
    /// `state` local), never `mem.getDisplayState()` — see the definition.
    void patchMixedTextBand(Memory& mem, const Memory::DisplayState& state,
                            const std::vector<Memory::VideoEvent>& events);
    // Frame counter — the EMULATED video-frame index, set each render()
    // (videoNow() / 65·scanlines): the publication index the idle gate
    // compares (cpuIdle_), and > 0 once a frame was published. Wraps
    // freely. The FLASH phase does not read it: flashPhase_ (textFlashPhase)
    // counts the same emulated time, so flash runs at the machine's own
    // 50/60 Hz (a //e) or 2.18 Hz (a ][ / ][+), not the host monitor's.
    uint32_t frameCounter = 0;
    // The emulated frame of the previous render(): decayPhosphor() fades the
    // whole phosphor history by the frames elapsed since (none when a >60 Hz
    // host repaints the same frame; all of it when the clock went back). The
    // TV blend has no history between frames.
    uint64_t lastEmuFrame_  = 0;
    void decayPhosphor(uint64_t emuFrame, uint64_t cycle);
    bool phosphorAlive_ = false;   // persistenceL80 may hold a non-zero byte
    // Half-period of the inverse-flashing animation. 16 frames @ 60 Hz →
    // 32-frame cycle ≈ 1.875 Hz, [B] Sather UtA IIe Table 3.3 p. 3-19 (page
    // image, "Vertical freq./32"); [D] MAME apple2video.cpp:1170
    // @ mame0289 (`frame_number() & 0x10`, toggles every 16 frames) and
    // AppleWin NTSC.cpp:444 @ d3c98bae (`(++g_nTextFlashCounter & 0xF) == 0`).
    static constexpr uint32_t kFlashHalfPeriodFrames = 16;
    // ][ / ][+: seconds a phase of the 555 at B3. [B] TI SLFS022K § 6.3.2 (text layer):
    // 0.693 (RA + RB) C = 229.5 ms high, 0.693 RB C = 228.7 ms low (parts: textFlashPhase).
    // Nominal: the parts' tolerance is not on the drawing, and no ][+ was timed. [A] (by report,
    // applefritter node/33642) an Apple-1 replica's cursor 555: 544 ms measured, 457 ms by its parts.
    static constexpr double kFlash555HalfPeriod = 0.2291;
    /// Set each render(): the //e from frameCounter, the ][/][+ from its
    /// 555 timer (2.18 Hz in emulated time).
    bool flashPhase_ = false;
    int  flashOverride_ = -1;   // setFlashPhaseOverride
    int  palEncOverride_ = -1;  // setPalEncoderOverride

    // `col0`/`col1` bound rendering to the byte-column window [col0, col1) of
    // a mid-scanline beam split; the default is the full width. Hi-res still
    // decodes the whole scanline (the NTSC artifact window needs its
    // neighbours) and clips only the write-back.
    // `state` is passed in, never re-read from mem: page select, 80STORE base
    // and ALTCHAR all switch mid-frame, not just the mode, so each band paints
    // with its own. The full-frame path passes render()'s published `state`.
    //
    // `clipY0`/`clipY1` clip the row/block painters to exact scanlines for
    // non-row-aligned beam splits: bandRows() hands a straddled text row (or
    // lo-res block row) to BOTH adjacent bands, and each paints only the
    // scanlines inside its own [clipY0, clipY1) window.
    void renderText  (Memory& mem, const Memory::DisplayState& state,
                      int firstRow, int lastRow, int col0 = 0, int col1 = 40,
                      int clipY0 = 0, int clipY1 = kHeight);
    void renderLoRes (Memory& mem, const Memory::DisplayState& state,
                      int firstRow, int lastRow, int col0 = 0, int col1 = 40,
                      int clipY0 = 0, int clipY1 = kHeight);
    void renderLoResDouble(Memory& mem, const Memory::DisplayState& state,
                           int firstRow, int lastRow,           // DLGR (80-col)
                           int clipY0 = 0, int clipY1 = kHeight);
    void renderHiRes (Memory& mem, const Memory::DisplayState& state,
                      int firstScanline, int lastScanline, int col0 = 0, int col1 = 40);
    // 7M LORES (Apple2Display_LoRes7M.cpp): a //e in lo-res graphics with
    // 80COL off and AN3 low shifts the lo-res pattern at HIRES40 speed —
    // [B] Sather, Understanding the Apple IIe, p. 8-22. Drawn as the
    // undelayed HGR bytes the shift register sees (sevenMLoresByte).
    static bool sevenMLores(const Memory& mem, const Memory::DisplayState& state);
    void renderSevenMLores(Memory& mem, const Memory::DisplayState& state,
                           int firstRow, int lastRow, int col0, int col1,
                           int clipY0, int clipY1);
    void sevenMLoresStream(const Memory& mem, const Memory::DisplayState& state,
                           int y, uint8_t (&stream)[560]) const;
    // The column in flight at a mid-line change of shift rate
    // (Apple2Display_Beam.cpp, Apple2VideoDecode.h § ShiftLoad): what byte
    // column `col` of scanline `y` loads in `st`. False for the 80-column
    // and double modes, which are not modelled; rateChanges() also leaves
    // the ][ / ][+ out.
    bool singleResLoad(const Memory& mem, const Memory::DisplayState& st,
                       int y, int col, pom2::a2v::ShiftLoad& out) const;
    bool rateChanges(const Memory& mem, const Memory::DisplayState& left,
                     const Memory::DisplayState& right, int y, int col,
                     pom2::a2v::ShiftLoad& l, pom2::a2v::ShiftLoad& r) const;
    // TEXT40's pattern for `screenByte` on glyph row `gy`, as dots (bit 0
    // first), the eighth dot included (Apple2Display.cpp, beside glyphRows7).
    uint8_t text40Pattern(const Memory& mem, const Memory::DisplayState& st,
                          uint8_t screenByte, int gy) const;
    // Rewrite, in the signal, the column before a beam segment starting at
    // `col` when the switch between `left` and `right` changes the rate.
    void signalInFlightColumn(const Memory& mem, const Memory::DisplayState& left,
                              const Memory::DisplayState& right, int col,
                              int y0, int y1);
    // Single HGR under a Le Chat Mauve / Video-7 card, at the card's native
    // 560-dot output (each HGR dot = 2 frame80 dots). `hm` is what the card
    // makes of the switches (LeChatMauveCard::hgrMode): the LCM colour rule
    // (2-bit cell colour, 3-bit window — docs/chatmauve_plan.md § 3.2, pixel
    // for pixel [D] AppleWin `UpdateHiResRGBCell`, RGBMonitor.cpp:652
    // @ d3c98bae), plain monochrome, or the
    // Eve's own changes to it (eveHgrRules). FgBg is not handled here (see
    // renderHgrDuochrome).
    void renderHiResChatMauve80(Memory& mem, const Memory::DisplayState& state,
                                int firstScanline, int lastScanline,
                                LeChatMauveCard::HgrMode hm);
    // Foreground/background HGR: the bitmap in MAIN $2000-$3FFF, and at the
    // same address in AUX one byte of colours per 7-dot block. Two cards
    // have it with the nibbles the other way round — the Video-7's F/B mode
    // (AN3 off, 80COL off; hi nibble = foreground) and the Eve's CP280
    // (table IX-1; hi nibble = background) — hence `auxHiIsForeground`.
    // Each HGR dot becomes 2 dots in frame80. Callers gate on `auxRam`.
    void renderHgrDuochrome(Memory& mem, const Memory::DisplayState& state,
                            int firstScanline, int lastScanline,
                            bool auxHiIsForeground);
    // Eve COL280A/B (table IX-1): the 560-dot stream (aux then main per
    // column, bit 0 first) in 2-dot cells, code = dot + 2 × next dot, through
    // one of two fixed 4-colour palettes — read off Purplesoft's `& PLOT`
    // (see the definition). Each cell = 2 dots in frame80.
    void renderDhgrCol280(Memory& mem, const Memory::DisplayState& state,
                          int firstScanline, int lastScanline, bool paletteB);
    // RVB Graph single HGR: C0-C3 / B0-B3 by dot position and the S options
    // (dotted lines, four-colour system) — see the definition for the
    // manual's rules. Each HGR dot = 2 dots in frame80.
    void renderHiResRvbGraph(Memory& mem, const Memory::DisplayState& state,
                             int firstScanline, int lastScanline);
    // Video-7 single HGR with AN3 on: MAME's artifact-run rule, 560 dots.
    void renderHiResVideo7(Memory& mem, const Memory::DisplayState& state,
                           int firstScanline, int lastScanline);
    // One-colour text: the text rows of a band, white → `colour`, in
    // whichever framebuffer the band was painted into — Eve TXTGREEN (palette
    // code 12) and the RVB Graph's CT. Text is black and white before this
    // pass, so the remap is exact.
    // [x0, x1) bounds the tint to the columns a clipped beam segment painted,
    // in the current buffer's dots; x1 < 0 = the whole line.
    void textTintPass(const Memory& mem, const Memory::DisplayState& state, int scanY0, int scanY1,
                      int x0 = 0, int x1 = -1);
    bool renderChatMauveGrMixed(Memory& mem, const Memory::DisplayState& state,
                                int scanY0, int scanY1);
    void tintText(const Memory::DisplayState& state, int scanY0, int scanY1,
                  uint32_t colour, uint32_t background = 0, int x0 = 0, int x1 = -1,
                  const Memory* keepInverseOf = nullptr);
    // The RGB-card pipeline is selected AND a card is plugged. Without the
    // card ChatMauveRGB silently renders as ColorNTSC (a real machine pulled
    // out of its adapter still has composite on the wire).
    bool chatMauveActive() const {
        return hiResMode == HiResMode::ChatMauveRGB && chatMauve != nullptr;
    }
    void renderInternalBandImpl(Memory& mem, const Memory::DisplayState& state,
                                int scanY0, int scanY1);
    void renderMonoGraphics(Memory& mem, const Memory::DisplayState& state,
                            int firstScanline, int lastScanline);
    bool isMonochrome() const {
        return hiResMode == HiResMode::MonoWhite || hiResMode == HiResMode::MonoGreen ||
               hiResMode == HiResMode::MonoAmber;
    }
    // IIe-only. Renders text rows [firstRow, lastRow) into `frame80` at
    // 560×192. Reads aux RAM for even columns and main RAM for odd
    // columns (per AppleWin's scanner). `altCharSet` toggles flashing
    // inverse vs. mousetext+non-flashing inverse (the IIe ALTCHAR switch).
    void renderText80(Memory& mem, const Memory::DisplayState& state,
                      int firstRow, int lastRow,
                      int clipY0 = 0, int clipY1 = kHeight);
    // IIe-only. Renders DHGR scanlines [firstScanline, lastScanline) into
    // `frame80`. Reads main + aux HGR pages: aux byte at offset c
    // contributes 7 bits to dots [c*14 .. c*14+6], main byte contributes
    // dots [c*14+7 .. c*14+13]. Color: each 4 consecutive dots form a
    // 4-bit lo-res palette index (560 dots → 140 color cells per line).
    // Monochrome HiResModes render dot-by-dot luminance through the
    // selected phosphor.
    void renderDhgr  (Memory& mem, const Memory::DisplayState& state,
                      int firstScanline, int lastScanline);
    // Colour TEXT with an RGB card: 40 columns, char code from main RAM, the
    // aux byte at the same text address holds the cell's two lo-res colours.
    // Video-7 F/B text (DHIRES on, i.e. AN3 off, and 80COL off: [D] MAME
    // apple2video.cpp:785 @ mame0289) has the foreground in the high nibble;
    // the Eve's TXT16 ($C0B9, 80COL off) has the BACKGROUND there
    // (manual IV-2.2: `POKE -16199,16*F+C`... F = fond) — `auxHiIsForeground`.
    // The 7-bit glyph row is doubled to 14 dots, each dot painted fg/bg.
    // Renders rows [firstRow, lastRow) into `frame80` at 560 wide. Port of
    // MAME `apple2video.cpp` text_update (:788-791) + render_line_color_array
    // (:571-583) @ e1479b7a.
    void renderTextChatMauveFgBg(Memory& mem, const Memory::DisplayState& state,
                                 int firstRow, int lastRow,
                                 int clipY0, int clipY1, bool auxHiIsForeground);
    // The MIXED text window under the card's HGR when the card says colour
    // text (Video-7 F/B, Eve TXT16): MAME renders mixed rows through
    // text_update, whose RGB branch ignores the upper part. False = not that
    // case, nothing painted.
    bool renderChatMauveMixedColourText(Memory& mem, const Memory::DisplayState& state,
                                        int scanY0, int scanY1);
    // Horizontally double scanlines [first, last) of `frame` into `frame80`.
    // Used when mixed-mode HGR is on top and 80-col text is at the bottom.
    void upscaleFrameToFrame80(int firstScanline, int lastScanline);

    // Populate signalBuf from RAM for the active display state. Returns
    // true on success (HGR / DHGR / 40-col text / lo-res / DLGR).
    // Called from render() for ColorCompositeOE, ColorCompositeOECpu and
    // ColorAppleWin, and from finishBurstFrame on the LUT pipelines for a line
    // whose dot stream reaches the monitor (a killed burst, or a PAL //e line
    // whose trap is out).
    // `events` is the mid-frame video soft-switch log: when non-empty the
    // signal is recomposed band-by-band (beam-racing) so mid-scanline mode
    // switches land in the composite waveform; when empty the whole frame is
    // painted from the single end-of-frame display state (fast path).
    bool fillCompositeSignal(Memory& mem,
                             const std::vector<Memory::VideoEvent>& events);

    // CPU OpenEmulator demod: demodulate signalBuf (560×192 R8) rows
    // [0, rows) into frame80 (560×192 RGBA) — the same Y/U/V math as the
    // GLSL demod shader, run on the CPU (per-row 1D FIR, so a row limit is
    // exact). Used by HiResMode::ColorCompositeOECpu and mixed OE frames;
    // scheduled via pendingCpuDemodRows_ + finishPendingCpuDemod().
    void renderCompositeOeCpu(int rows);
    // 0 = none; else demod rows [0, n). Armed only by scheduleCpuDemodInto80();
    // cleared by render() (a demod armed against the previous frame's signal
    // must never fire onto this frame's pixels) and by finishPendingCpuDemod().
    int  pendingCpuDemodRows_ = 0;

    // The actual frame dispatch (text / hires / dhgr / mixed). render()
    // is a thin wrapper that calls this then optionally fills signalBuf.
    /// Full-frame repaint of the PUBLISHED frame — `state` is render()'s,
    /// not the live one (see the definition).
    void renderInternal(Memory& mem, const Memory::DisplayState& state);
    void renderInternalBand(Memory& mem, const Memory::DisplayState& state,
                            int scanY0, int scanY1);
    // Column-bounded variant of renderInternalBand: paints the rectangle
    // [scanY0, scanY1) × [col0, col1). The legacy 280-wide path (text /
    // hi-res / lo-res) threads the column window into its painters; the
    // 560-wide IIe / Le Chat Mauve modes (80-col, DHGR, DLGR, Chat Mauve)
    // paint full width into frame80 then save/restore the columns outside the
    // window (their painters carry cross-column context). Mixing a 280-wide
    // and a 560-wide segment on one scanline targets different buffers and is
    // a documented v1 scope-out.
    void renderInternalSegment(Memory& mem, const Memory::DisplayState& state,
                               int scanY0, int scanY1, int col0, int col1);
    // True when `state` renders through the legacy 280-wide path (so a
    // mid-scanline column split is meaningful). Mirrors the branch
    // conditions at the top of renderInternalBand.
    bool usesLegacyPath(Memory& mem, const Memory::DisplayState& state) const;
    // Shared beam-race decomposition: sorts `events` into raster order, builds
    // per-scanline column segments [col0, col1), merges vertically-identical
    // scanlines into bands, and invokes `paint(state, y0, y1, col0, col1)` for
    // each band × column segment. Both renderBeamRacing (RGBA) and
    // fillCompositeSignal (composite signal) drive their painters through it,
    // so the two horizontal-split replays can never diverge.
    // `startLatch` + the per-segment latch: the Chat Mauve mode latch is
    // walked in parallel with DisplayState from the same event log ($C05E/F
    // rising edges clock the $C00C/D level), so a mid-frame latch change
    // paints each band with the value of ITS moment. Callers without a card
    // pass 0b11 (COL140) and ignore the parameter.
    // `beforeBand`, when set, is called with each band's first line before
    // its segments paint: render() points it at Memory::videoRewindTo, so
    // the painters read the RAM that band was fetched from. It also means
    // RAM is beam-exact, so the one-way page-flip shortcut stands down.
    static void forEachBeamSegment(
        const Memory::DisplayState& frameStart,
        std::vector<Memory::VideoEvent> events,
        VideoStandard std,
        uint8_t startLatch,
        const std::function<void(const Memory::DisplayState&,
                                 int y0, int y1, int col0, int col1,
                                 uint8_t latch)>& paint,
        const std::function<void(int)>* beforeBand = nullptr);
    // Set by render() for the length of one paint while the video write log
    // describes the published frame (Memory::videoRewindBegin); empty
    // otherwise. Every forEachBeamSegment call in this class passes it.
    std::function<void(int)> bandHook_;
    // One paint's beam-time RAM: rewinds video RAM to the published frame's
    // start, adds a Cut event per line where a logged write changes what the
    // beam fetched, arms bandHook_, and puts RAM back on every way out.
    // Cut lines for a frame with NO soft-switch event: the full-frame paths
    // paint in these bands instead (renderInternalBeamTime, the composite
    // full-frame band), so they keep their own buffer domain. Frames with
    // events get Cut events instead.
    std::vector<uint16_t> beamCuts_;
    void renderInternalBeamTime(Memory& mem, const Memory::DisplayState& state);
    bool patchMixedTextByCuts(Memory& mem, const Memory::DisplayState& state);
    struct BeamTimeRam {
        BeamTimeRam(Apple2Display& d, Memory& m, std::vector<Memory::VideoEvent>& events);
        ~BeamTimeRam();
        Apple2Display& display; Memory& mem; bool on;
    };
    const std::function<void(int)>* bandHook() const { return bandHook_ ? &bandHook_ : nullptr; }
    void renderBeamRacing(Memory& mem, std::vector<Memory::VideoEvent> events);
    // The Chat Mauve latch for the band being painted by the beam-raced
    // replay (renderDhgr consumes it); < 0 outside a replay = ask the card.
    int bandLatch_ = -1;
    // Set for the duration of a beam-raced frame whose segments do NOT all
    // live in the same buffer (a mid-frame 80-col ⇄ 40-col switch). See
    // renderBeamRacing.
    bool force560_ = false;

    static void applyVideoEvent(Memory::DisplayState& state, Memory::VideoEventKind kind,
                                bool value);

    // Address of the first byte of HGR scanline `y` in the active page.
    static uint16_t hgrRowAddress(int y, bool page2);

    // Apple II lo-res palette (16 colours) — [D] MAME apple2_palette[] @
    // mame0289; its formula is at the definition.
    static const uint32_t kLoResPalette[16];
    /// The composite palette of the machine rendered: kLoResPalette, or on
    /// a PAL //e the colours of its own encoder (PalColourEncoder.h).
    const uint32_t* compositePalette() const;
    /// Set by render(): the machine is a PAL //e, whose colour is encoded by
    /// the circuit of PalColourEncoder.h, not demodulated from the dots.
    bool palEncoder_ = false;
    /// The palette of the RGB card plugged: the resistor DAC of the Féline and
    /// the RVB Graph, or the capture for the others (ChatMauvePalette.h).
    const uint32_t* chatMauvePalette() const;
};

#endif // POM2_APPLE2_DISPLAY_H
