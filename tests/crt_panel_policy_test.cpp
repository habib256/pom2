// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// CrtPanelPolicy.h — which CRT Settings controls the window shows, greys or
// leaves out, on every display mode. The table is the audit of 2026-12-05
// (the header's comment); `crt_panel_wiring` and `crt_glass_knobs` measure
// the renderers against the same policy, so a renderer that changes what it
// reads fails one of them.

#include "CrtPanelPolicy.h"
#include "ScreenEffects.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {

using pom2::crt::Monitor;
using namespace pom2::crtpanel;

Layout lay(Monitor m, bool pal = false, bool glass = true, bool card = false)
{
    Inputs in;
    in.monitor = m;
    in.palEncoder = pal;
    in.crtEffects = glass;
    in.rgbCardPlugged = card;
    in.shadowMaskOn = true;
    in.glowOn = true;
    return layoutFor(in);
}

const Monitor kAll[] = {
    Monitor::ColorNtsc, Monitor::ColorMedium, Monitor::Color4Bit, Monitor::ChatMauve,
    Monitor::CompositeOE, Monitor::CompositeOECpu, Monitor::MonoWhite, Monitor::MonoGreen,
    Monitor::MonoAmber, Monitor::AppleWin,
};

bool isDecoded(Monitor m) { return m == Monitor::CompositeOE || m == Monitor::CompositeOECpu; }

void testFamilies()
{
    assert(familyOf(Monitor::CompositeOE, false) == Family::Decoded);
    assert(familyOf(Monitor::CompositeOECpu, false) == Family::Decoded);
    assert(familyOf(Monitor::AppleWin, false) == Family::AppleWin);
    for (Monitor m : {Monitor::ColorNtsc, Monitor::ColorMedium, Monitor::Color4Bit})
        assert(familyOf(m, false) == Family::Table && familyOf(m, true) == Family::Table);
    for (Monitor m : {Monitor::MonoWhite, Monitor::MonoGreen, Monitor::MonoAmber})
        assert(familyOf(m, false) == Family::Monochrome);
    // The RGB mode with no card paints the composite table (Apple2Display
    // chatMauveActive); with a card, digital colour.
    assert(familyOf(Monitor::ChatMauve, false) == Family::Table);
    assert(familyOf(Monitor::ChatMauve, true) == Family::Rgb);
    for (Monitor m : kAll) {
        assert(std::strlen(modeLabel(m)) > 0);
        assert(std::strlen(familyText(familyOf(m, true))) > 0);
    }
    std::printf("  ok: every display mode has a family, a label and a sentence\n");
}

void testSignal()
{
    for (Monitor m : kAll) {
        for (bool pal : {false, true}) {
            const Layout l = lay(m, pal);
            const Family f = l.family;
            const bool composite = f == Family::Decoded || f == Family::AppleWin || f == Family::Table;
            // Decoder-only switches: the OpenEmulator modes, nowhere else.
            assert(l.shown(Control::PalDelayLine) == isDecoded(m));
            assert(l.shown(Control::CrispText) == isDecoded(m) &&
                   "Crisp full-screen TEXT: AppleWin and the tables always draw it crisp");
            // MIXED text: every composite colour mode, the colour tables
            // included, on any machine but a PAL //e.
            assert(l.shown(Control::MixedText) == (composite && !pal));
            assert((std::strlen(mixedTextDefaultText(f)) > 0) == composite &&
                   "the window says what the mode's own way is");
            // The monitor: PAL //e = the two PAL monitors and cross-colour;
            // otherwise the one NTSC monitor; none without a colour burst.
            assert(l.shown(Control::PalMonitor) == (composite && pal));
            assert(l.shown(Control::CrossColour) == (composite && pal));
            assert(l.shown(Control::NtscMonitor) == (composite && !pal));
            assert(l.groupShown(Group::Signal) == composite);
            // None of them needs the glass.
            const Layout off = lay(m, pal, false);
            for (Control c : {Control::PalDelayLine, Control::CrispText, Control::MixedText,
                              Control::PalMonitor, Control::CrossColour, Control::NtscMonitor})
                assert(off.at(c) == l.at(c));
        }
    }
    // RGB through a card, and monochrome: no colour burst, no Signal group.
    assert(!lay(Monitor::ChatMauve, false, true, true).groupShown(Group::Signal));
    assert(lay(Monitor::ChatMauve, false, true, false).groupShown(Group::Signal));
    std::printf("  ok: Signal controls only where a decoder or the burst reads them\n");
}

void testPictureAndGlass()
{
    for (Monitor m : kAll) {
        const Layout on = lay(m), off = lay(m, false, false);
        for (std::size_t i = 0; i < kControls; ++i) {
            const auto c = static_cast<Control>(i);
            const Group g = groupOf(c);
            if (g != Group::Picture && g != Group::Glass) continue;
            assert(on.live(c) && "every Picture and Glass control acts with the glass on");
            const bool decoderKnob = isDecoded(m) && (c == Control::Hue || c == Control::Sharpness);
            if (decoderKnob) {
                assert(off.live(c) && "the decoder's hue and sharpness act with the glass off");
            } else {
                assert(off.at(c) == State::Disabled && off.why(c) != nullptr &&
                       "the glass pass's knobs grey out with it, saying why");
            }
        }
        // The decoder's chroma kernel only widens above 0.5.
        assert(on.sharpnessMin == (isDecoded(m) ? 0.5f : 0.0f));
    }
    // Value-dependent greys.
    Inputs in;
    in.monitor = Monitor::MonoGreen;
    in.shadowMaskOn = false;
    in.glowOn = false;
    const Layout l = layoutFor(in);
    assert(l.at(Control::MaskStrength) == State::Disabled && l.why(Control::MaskStrength));
    assert(l.at(Control::GlowRadius) == State::Disabled && l.at(Control::GlowThreshold) == State::Disabled);
    assert(l.live(Control::ShadowMask) && l.live(Control::Glow));
    std::printf("  ok: Picture and Glass need the glass, but the decoder's own knobs\n");
}

void testHeader()
{
    Inputs in;
    in.monitor = Monitor::MonoAmber;
    assert(layoutFor(in).live(Control::MonitorFrame));
    in.crtEffects = false;
    assert(layoutFor(in).live(Control::MonitorFrame) && "the frame does not need the glass");
    in.voxelView = true;
    assert(layoutFor(in).at(Control::MonitorFrame) == State::Disabled);
    // The shader warning: only for the mode that uses the shader, only once it failed.
    in = Inputs{};
    in.monitor = Monitor::CompositeOE;
    assert(!layoutFor(in).shaderWarning);
    in.shaderFailed = true;
    assert(layoutFor(in).shaderWarning);
    in.monitor = Monitor::CompositeOECpu;
    assert(!layoutFor(in).shaderWarning && "the CPU mode has no shader");
    in.monitor = Monitor::ColorNtsc;
    assert(!layoutFor(in).shaderWarning);
    std::printf("  ok: the frame is independent of the glass; the warning only where it is true\n");
}

void testGroupsCoverEveryControl()
{
    int counts[4] = {0, 0, 0, 0};
    for (std::size_t i = 0; i < kControls; ++i) ++counts[static_cast<int>(groupOf(static_cast<Control>(i)))];
    assert(counts[0] == 1 && counts[1] == 6 && counts[2] == 6 && counts[3] == 11);
    std::printf("  ok: 1 header + 6 signal + 6 picture + 11 glass controls\n");
}

void testScreenRoutes()
{
    using Mode = Apple2Display::HiResMode;
    pom2::NtscParams knobs;
    knobs.hue = 0.2f;
    knobs.sharpness = 0.9f;
    knobs.scanlines = 0.7f;

    for (auto mode : {Mode::ColorCompositeOE, Mode::ColorCompositeOECpu,
                      Mode::ColorNTSC, Mode::ChatMauveRGB, Mode::MonoGreen}) {
        const bool gpu = mode == Mode::ColorCompositeOE;
        const bool oe = gpu || mode == Mode::ColorCompositeOECpu;
        for (bool ready : {false, true})
            for (bool sharp : {false, true})
                for (bool mixed : {false, true}) {
                    const auto route = pom2::screenRoute(mode, ready, sharp, mixed);
                    assert(route.decodeSignal == (gpu && ready && !sharp && !mixed));
                    const auto glass = route.glassParams(knobs);
                    assert(glass.hue == (oe ? 0.0f : knobs.hue));
                    assert(glass.sharpness == (oe ? 0.5f : knobs.sharpness));
                    assert(glass.scanlines == knobs.scanlines);
                }
    }
}

}  // namespace

int main()
{
    std::printf("crt_panel_policy:\n");
    testScreenRoutes();
    testFamilies();
    testSignal();
    testPictureAndGlass();
    testHeader();
    testGroupsCoverEveryControl();
    std::printf("crt_panel_policy OK\n");
    return 0;
}
