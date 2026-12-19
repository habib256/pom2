// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// MainWindow_CrtPanel — the per-monitor CRT settings and the CRT Settings
// window's host: load (with the one-time carry-over of the old global
// `ntsc_*` keys), save, the switch of look when the display mode changes, and
// the glue that feeds the window (`CrtSettings_ImGui.cpp`) and applies what it
// returns.
//
// The layers are `CrtPresets.h` (tested by `crt_presets`), which control the
// window shows where is `CrtPanelPolicy.h` (`crt_panel_policy`); this file is
// the part that needs the machine and a settings file. One rule
// crosses the two: the parameters the processors run on (`ntscFx->getParams()`)
// are always `Overrides::resolve(current monitor)` — nothing writes a look
// into them directly, or the next change of display mode would lose it.

#include "BurstMonitor.h"
#include "EmulationController.h"
#include "MainWindow.h"

#include "Apple2Display.h"
#include "CrtPresets.h"
#include "crtsettings/CrtSettings_ImGui.h"
#include "MixedTextChoice.h"
#include "NtscPostProcessor.h"
#include "Settings.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>

namespace {

using pom2::crt::Field;
using pom2::crt::Monitor;

Monitor monitorFor(Apple2Display::HiResMode mode)
{
    using M = Apple2Display::HiResMode;
    switch (mode) {
        case M::ColorNTSC:           return Monitor::ColorNtsc;
        case M::ColorCompMedium:     return Monitor::ColorMedium;
        case M::ColorComp4Bit:       return Monitor::Color4Bit;
        case M::ChatMauveRGB:        return Monitor::ChatMauve;
        case M::ColorCompositeOE:    return Monitor::CompositeOE;
        case M::ColorCompositeOECpu: return Monitor::CompositeOECpu;
        case M::MonoWhite:           return Monitor::MonoWhite;
        case M::MonoGreen:           return Monitor::MonoGreen;
        case M::MonoAmber:           return Monitor::MonoAmber;
        case M::ColorAppleWin:       return Monitor::AppleWin;
    }
    return Monitor::CompositeOE;
}

/// The browser build caps the tube curvature: the canvas is letterboxed by
/// the page, and a deep barrel leaves black corners the page cannot hide.
/// Applied to what is SHOWN, never to what is stored.
pom2::NtscParams shown(pom2::NtscParams p)
{
#ifdef __EMSCRIPTEN__
    p.barrel = std::min(p.barrel, 0.03f);
#endif
    return p;
}

}  // namespace

void MainWindow::loadCrtSettings()
{
    crtOverrides_ = std::make_unique<pom2::crt::Overrides>();
    pom2::crt::Overrides& ov = *crtOverrides_;
    const pom2::NtscParams defaults;

    // One-time carry-over. Until 2026-11-05 there was ONE look for every
    // display mode, in fourteen `ntsc_*` keys. A value the user had moved off
    // the default becomes an override on every monitor — the picture they
    // tuned is the picture they get, on whichever mode they were using — and
    // a value still at its default becomes nothing, so the presets apply.
    if (!settings->getBool("crt_per_monitor", false)) {
        for (std::size_t f = 0; f < pom2::crt::kFields; ++f) {
            const auto field = static_cast<Field>(f);
            const char* legacy = pom2::crt::info(field).legacy;
            if (!legacy || !settings->has(legacy)) continue;
            const float def = pom2::crt::get(defaults, field);
            const float v   = pom2::crt::clampField(field, settings->getFloat(legacy, def));
            if (std::fabs(v - def) > 1e-4f)
                for (std::size_t m = 0; m < pom2::crt::kMonitors; ++m)
                    ov.set(static_cast<Monitor>(m), field, v);
            settings->erase(legacy);
        }
    }

    for (std::size_t m = 0; m < pom2::crt::kMonitors; ++m)
        for (std::size_t f = 0; f < pom2::crt::kFields; ++f) {
            const auto mon   = static_cast<Monitor>(m);
            const auto field = static_cast<Field>(f);
            const std::string key = pom2::crt::settingKey(mon, field);
            // `Overrides::set` clamps: only values made in the panel are
            // slider-bounded, and a hand-edited `…_center_lighting=0` is
            // 1/0 in the glass shader — a black screen everywhere.
            if (settings->has(key)) ov.set(mon, field, settings->getFloat(key, 0.0f));
        }

    pom2::NtscParams global;
    global.palMode   = settings->getBool("ntsc_pal",        global.palMode);
    global.textSharp = settings->getBool("ntsc_text_sharp", global.textSharp);
    // The MIXED band's text: `default` | `coloured` | `crisp`
    // (MixedTextChoice.h). It was a tick box, `ntsc_mixed_text_sharp`, on main
    // for one day (2026-12-05) and in no release: read once when the new key
    // is absent (true = crisp), never written again, erased at the next save.
    if (settings->has("ntsc_mixed_text"))
        global.mixedText = pom2::mixedTextFromKey(
            settings->getString("ntsc_mixed_text", "default").c_str(), global.mixedText);
    else if (settings->getBool("ntsc_mixed_text_sharp", false))
        global.mixedText = pom2::MixedText::Crisp;
    // Which PAL monitor answers the colour burst (BurstMonitor.h PalMonitor).
    // Machine-facing like the two above: one setting, not one per monitor.
    if (display)
        display->setPalMonitor(static_cast<int>(pom2::palMonitorFromKey(
            settings->getString("pal_monitor", "").c_str())));
    if (display)
        display->setCrossColour(settings->getFloat("pal_cross_colour", pom2::kCrossColourGain));

    // The display mode may not be restored yet at this point of the
    // constructor; `syncCrtMonitor` corrects the choice on the first frame.
    const Monitor mon = display ? monitorFor(display->getHiResMode())
                                : Monitor::CompositeOE;
    crtMonitor_ = static_cast<int>(mon);
    // The postprocessor's constructor is GL-free; `initialize()` stays lazy.
    ntscFx = std::make_unique<pom2::NtscPostProcessor>();
    ntscFx->setParams(shown(ov.resolve(mon, global)));
}

void MainWindow::saveCrtSettings()
{
    if (!crtOverrides_) return;
    const pom2::crt::Overrides& ov = *crtOverrides_;
    settings->setBool("crt_per_monitor", true);
    for (std::size_t m = 0; m < pom2::crt::kMonitors; ++m)
        for (std::size_t f = 0; f < pom2::crt::kFields; ++f) {
            const auto mon   = static_cast<Monitor>(m);
            const auto field = static_cast<Field>(f);
            const std::string key = pom2::crt::settingKey(mon, field);
            // Absent means "the preset": a field put back to its preset
            // leaves no key, so a later preset reaches it.
            if (ov.has(mon, field)) settings->setFloat(key, ov.value(mon, field));
            else if (settings->has(key)) settings->erase(key);
        }
    if (ntscFx) {
        const pom2::NtscParams& p = ntscFx->getParams();
        settings->setBool("ntsc_pal",        p.palMode);
        settings->setBool("ntsc_text_sharp", p.textSharp);
        settings->setString("ntsc_mixed_text", pom2::mixedTextKey(p.mixedText));
        if (settings->has("ntsc_mixed_text_sharp")) settings->erase("ntsc_mixed_text_sharp");
    }
}

void MainWindow::syncCrtMonitor()
{
    if (!crtOverrides_ || !display) return;
    const int now = static_cast<int>(monitorFor(display->getHiResMode()));
    if (now == crtMonitor_ && ntscFx) return;
    pom2::NtscParams global;
    if (ntscFx) global = ntscFx->getParams();
    else        ntscFx = std::make_unique<pom2::NtscPostProcessor>();
    crtMonitor_ = now;
    ntscFx->setParams(shown(crtOverrides_->resolve(static_cast<Monitor>(now), global)));
}

// ─── CRT Settings ────────────────────────────────────────────────────────
//
// The window itself is `CrtSettings_ImGui.cpp`, and which control it shows on
// which display mode is `CrtPanelPolicy.h`. This is the glue: it hands the
// window what is on screen, and applies what comes back — the per-monitor
// layers through `Overrides::resolve`, the PAL monitor settings to the
// display (and to `state.cfg` at once, as they always were).
void MainWindow::renderNtscSettingsWindow()
{
    if (!show(pom2::PanelId::Crt)) return;
    if (!crtOverrides_) loadCrtSettings();
    syncCrtMonitor();

    pom2::CrtSettingsView v;
    const Monitor mon = static_cast<Monitor>(crtMonitor_);
    v.inputs.monitor        = mon;
    v.inputs.rgbCardPlugged = display && display->getHiResMode() == Apple2Display::HiResMode::ChatMauveRGB &&
                              !display->compositeColourPipeline();
    // The PAL //e's colour circuit, not the video standard: a //c PAL or a
    // ][+ on 50 Hz has the timing and none of it, and the renderer answers
    // them with the NTSC monitor (palEncoder_).
    v.inputs.palEncoder     = display && display->palEncoderActive();
    v.inputs.voxelView      = show(pom2::PanelId::Voxel);
    v.inputs.shaderFailed   = ntscFx->failed();
    v.shaderError           = ntscFx->lastError();
#ifdef __EMSCRIPTEN__
    v.barrelMax = 0.03f;   // what `shown` lets through: a deeper slider would snap back
#endif
    v.params       = ntscFx->getParams();
    v.overrides    = crtOverrides_.get();
    v.crtEffects   = crtEffectsEnabled;
    v.monitorFrame = monitorArtworkEnabled;
    if (display) {
        v.palMonitor  = display->palMonitor();
        v.crossColour = display->crossColour();
    }

    pom2::renderCrtSettingsWindow(v, &show(pom2::PanelId::Crt), pom2::palette());

    crtEffectsEnabled     = v.crtEffects;
    monitorArtworkEnabled = v.monitorFrame;
    if (v.paramsChanged)
        ntscFx->setParams(shown(crtOverrides_->resolve(mon, v.params)));   // `params` carries PAL / crisp text
    if (display && v.palMonitorChanged) {
        display->setPalMonitor(v.palMonitor);
        settings->setString("pal_monitor", pom2::palMonitorKey(
                            static_cast<pom2::PalMonitor>(display->palMonitor())));
    }
    if (display && v.crossColourChanged) {
        display->setCrossColour(v.crossColour);   // clamps, and refuses a NaN
        settings->setFloat("pal_cross_colour", display->crossColour());
    }
}
