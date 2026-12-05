// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The CRT Settings knobs the RENDERER reads (Apple2Display::OeDemodParams:
// hue, sharpness, the PAL delay line, crisp TEXT, the MIXED text choice), measured
// on every display mode and on an NTSC and a PAL //e, against the window's
// policy (CrtPanelPolicy.h): a control the window shows as acting with the
// glass off must change the picture; one it hides must not. Each knob is
// rendered at two values and the two pictures compared.
//
// The GPU mode is read through its CPU twin (demodCompositeForCapture), which
// `oe_demod_gpu_cpu_parity` pins pixel-identical to the shader. The glass
// pass's knobs (brightness, scanlines, …) never reach Apple2Display: they are
// `crt_glass_knobs`'s.

#include "Apple2Display.h"
#include "CrtPanelPolicy.h"
#include "Memory.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <vector>

namespace {

using Mode = Apple2Display::HiResMode;
using pom2::crt::Monitor;
using namespace pom2::crtpanel;

Monitor monitorOf(Mode m)
{
    switch (m) {
        case Mode::ColorNTSC:           return Monitor::ColorNtsc;
        case Mode::ColorCompMedium:     return Monitor::ColorMedium;
        case Mode::ColorComp4Bit:       return Monitor::Color4Bit;
        case Mode::ChatMauveRGB:        return Monitor::ChatMauve;
        case Mode::ColorCompositeOE:    return Monitor::CompositeOE;
        case Mode::ColorCompositeOECpu: return Monitor::CompositeOECpu;
        case Mode::MonoWhite:           return Monitor::MonoWhite;
        case Mode::MonoGreen:           return Monitor::MonoGreen;
        case Mode::MonoAmber:           return Monitor::MonoAmber;
        case Mode::ColorAppleWin:       return Monitor::AppleWin;
    }
    return Monitor::ColorNtsc;
}

const Mode kModes[] = {
    Mode::ColorNTSC, Mode::ColorCompMedium, Mode::ColorComp4Bit, Mode::ChatMauveRGB,
    Mode::ColorCompositeOE, Mode::ColorCompositeOECpu, Mode::MonoWhite, Mode::MonoGreen,
    Mode::MonoAmber, Mode::ColorAppleWin,
};

enum class Screen { Text, Mixed, Hgr };

// One frame, no beam-raced switch. HGR lines alternate between two colours
// (purple/green, then blue/orange) so a delay line that averages a line with
// the one above has something to change; the text page is 'A's.
std::vector<uint32_t> frame(Mode mode, bool pal, Screen screen,
                            const Apple2Display::OeDemodParams& knobs, int& width)
{
    auto mem = std::make_unique<Memory>();
    Memory& m = *mem;
    m.setIIEMode(true);
    m.setVideoStandard(pal ? VideoStandard::PAL : VideoStandard::NTSC);
    for (int a = 0x2000; a < 0x4000; ++a) {
        const bool odd = ((a >> 10) & 1) != 0;   // HGR line y: bit 0 of y is address bit 10
        const uint8_t even = (a & 1) ? 0x55 : 0x2A, other = (a & 1) ? 0xAA : 0xD5;
        m.memWrite(static_cast<uint16_t>(a), odd ? other : even);
    }
    for (int a = 0x0400; a < 0x0800; ++a) m.memWrite(static_cast<uint16_t>(a), 0xC1);
    m.memRead(screen == Screen::Text ? 0xC051 : 0xC050);
    m.memRead(0xC057);
    m.memRead(0xC054);
    m.memRead(screen == Screen::Mixed ? 0xC053 : 0xC052);
    const uint64_t f = 65ull * static_cast<uint64_t>(pom2VideoTiming(m.videoStandard()).scanlinesPerFrame);
    m.setCycleCounter(f);
    m.beginVideoEventFrame();
    m.setCycleCounter(f + 200ull * 65);
    Apple2Display d;
    d.setHiResMode(mode);
    d.setAuxMemory(m.auxData());
    d.setOeDemodParams(knobs);
    d.render(m);
    d.demodCompositeForCapture();
    width = d.width();
    const uint32_t* px = d.pixels();
    return std::vector<uint32_t>(px, px + static_cast<std::size_t>(width) * 192);
}

bool differs(Mode mode, bool pal, Screen screen,
             const std::function<void(Apple2Display::OeDemodParams&)>& a,
             const std::function<void(Apple2Display::OeDemodParams&)>& b)
{
    Apple2Display::OeDemodParams pa, pb;
    a(pa);
    b(pb);
    int wa = 0, wb = 0;
    const auto fa = frame(mode, pal, screen, pa, wa);
    const auto fb = frame(mode, pal, screen, pb, wb);
    return wa != wb || fa != fb;
}

Layout policy(Mode mode, bool pal)
{
    Inputs in;
    in.monitor = monitorOf(mode);
    in.palEncoder = pal;
    in.crtEffects = false;   // what reaches the picture with no glass pass at all
    return layoutFor(in);
}

int checks = 0;
void expect(bool measured, bool expected, Mode mode, bool pal, const char* knob)
{
    ++checks;
    if (measured == expected) return;
    std::printf("FAIL: %s on %s (%s //e): the picture %s, the window %s it\n", knob,
                Apple2Display::hiResModeName(mode), pal ? "PAL" : "NTSC",
                measured ? "changes" : "does not change", expected ? "shows" : "does not show");
    assert(false && "the window and the renderer disagree");
}

}  // namespace

int main()
{
    std::printf("crt_panel_wiring:\n");
    for (bool pal : {false, true}) {
        for (Mode mode : kModes) {
            const Layout l = policy(mode, pal);

            // Crisp full-screen TEXT, on a full-screen TEXT frame.
            expect(differs(mode, pal, Screen::Text,
                           [](auto& p) { p.textSharp = true; },
                           [](auto& p) { p.textSharp = false; }),
                   l.shown(Control::CrispText), mode, pal, "Crisp full-screen TEXT");
            // ...and never on a MIXED frame: the owner's report of 2026-12-05.
            expect(differs(mode, pal, Screen::Mixed,
                           [](auto& p) { p.textSharp = true; },
                           [](auto& p) { p.textSharp = false; }),
                   false, mode, pal, "Crisp full-screen TEXT on a MIXED screen");

            // The MIXED text choice, on a MIXED frame: its three values.
            // Shown => one of them moves the picture; hidden => none does.
            // And the default is the mode's own way: on a decoder it equals
            // "Coloured", on a colour table "Crisp" (MixedTextChoice.h).
            {
                using pom2::MixedText;
                auto with = [](MixedText c) {
                    return [c](Apple2Display::OeDemodParams& p) { p.mixedText = c; };
                };
                const bool toColoured = differs(mode, pal, Screen::Mixed,
                                                with(MixedText::PipelineDefault),
                                                with(MixedText::Coloured));
                const bool toCrisp = differs(mode, pal, Screen::Mixed,
                                             with(MixedText::PipelineDefault),
                                             with(MixedText::Crisp));
                expect(toColoured || toCrisp, l.shown(Control::MixedText), mode, pal,
                       "MIXED text (any of its three values)");
                if (l.shown(Control::MixedText)) {
                    const bool table = l.family == Family::Table;
                    expect(toColoured, table, mode, pal, "MIXED text: default -> Coloured");
                    expect(toCrisp, !table, mode, pal, "MIXED text: default -> Crisp");
                }
                // ...and never on a screen with no MIXED band.
                expect(differs(mode, pal, Screen::Hgr, with(MixedText::Crisp),
                               with(MixedText::Coloured)),
                       false, mode, pal, "MIXED text on a full graphics screen");
            }

            // The PAL delay line, on lines that alternate colours.
            expect(differs(mode, pal, Screen::Hgr,
                           [](auto& p) { p.palMode = false; },
                           [](auto& p) { p.palMode = true; }),
                   l.shown(Control::PalDelayLine), mode, pal, "PAL decoding (delay line)");

            // Hue and sharpness reach the picture without the glass only
            // where they are the decoder's; elsewhere the glass pass reads
            // them (crt_glass_knobs).
            expect(differs(mode, pal, Screen::Hgr,
                           [](auto& p) { p.hue = 0.0f; },
                           [](auto& p) { p.hue = 0.2f; }),
                   l.live(Control::Hue), mode, pal, "Hue (glass off)");
            expect(differs(mode, pal, Screen::Hgr,
                           [](auto& p) { p.sharpness = 0.5f; },
                           [](auto& p) { p.sharpness = 1.0f; }),
                   l.live(Control::Sharpness), mode, pal, "Sharpness 0.5 -> 1 (glass off)");
            // Below 0.5 the decoder's kernel does not move: the window's
            // slider starts at 0.5 there (Layout::sharpnessMin).
            expect(differs(mode, pal, Screen::Hgr,
                           [](auto& p) { p.sharpness = 0.0f; },
                           [](auto& p) { p.sharpness = 0.5f; }),
                   false, mode, pal, "Sharpness 0 -> 0.5 (glass off)");
            assert((l.sharpnessMin == 0.5f) == l.live(Control::Sharpness));
        }
    }
    std::printf("  ok: %d knob/mode/machine cases, the window and the renderer agree\n", checks);
    std::printf("crt_panel_wiring OK\n");
    return 0;
}
