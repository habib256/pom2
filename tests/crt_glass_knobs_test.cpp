// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Every Picture and Glass control of the CRT Settings window moves the glass
// pass (CrtEffectStack), each rendered at two values over the same picture
// and the two outputs compared. The list of controls is CrtPanelPolicy.h's:
// a control the policy shows as acting with the glass on must have an entry
// here, and the entry must change the picture — so a knob added to the
// window without reaching the shader fails, and so does a shader uniform
// that stops being set.
//
// One more fact the window builds on is pinned with them: the glass pass's
// Sharpness acts on BOTH sides of 0.5 (the OpenEmulator decoder's only above
// it: crt_panel_wiring), so its slider keeps the whole 0..1 there.
//
// Needs a real GL context; exits 77 (ctest SKIP) where none can be made.

#include "CrtEffectStack.h"
#include "CrtPanelPolicy.h"
#include "NtscPostProcessor.h"
#include "Pom2GL.h"

#include <GLFW/glfw3.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <vector>

namespace {

constexpr int kSrcW = 560, kSrcH = 192;
constexpr int kDstW = 1120, kDstH = 768;   // 2x across, 4x down: scanlines and mask resolve

GLuint gTex = 0;

void upload(const std::vector<uint8_t>& rgba)
{
    if (gTex == 0) {
        glGenTextures(1, &gTex);
        glBindTexture(GL_TEXTURE_2D, gTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, gTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kSrcW, kSrcH, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
}

// Mid-level colours everywhere (so brightness, contrast, gain and gamma all
// have room), single-dot detail on the left half (sharpness, the cable), and
// white blocks (the glow) — up to the picture's edges (curvature, vignette).
std::vector<uint8_t> picture(bool dark = false)
{
    std::vector<uint8_t> px(static_cast<std::size_t>(kSrcW) * kSrcH * 4);
    for (int y = 0; y < kSrcH; ++y)
        for (int x = 0; x < kSrcW; ++x) {
            uint8_t* p = &px[(static_cast<std::size_t>(y) * kSrcW + x) * 4];
            uint8_t r = 150, g = 70, b = 110;                     // a muted purple
            if (x < kSrcW / 2 && (x & 1)) { r = 60; g = 140; b = 90; }   // dot pattern
            if ((y / 24) % 2 == 0 && (x / 40) % 4 == 3) r = g = b = 255;  // white blocks
            if (dark) r = g = b = 0;
            p[0] = r; p[1] = g; p[2] = b; p[3] = 255;
        }
    return px;
}

std::vector<uint8_t> read(GLuint t)
{
    std::vector<uint8_t> out(static_cast<std::size_t>(kDstW) * kDstH * 4, 0);
    glBindTexture(GL_TEXTURE_2D, t);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
    return out;
}

// A look where every dependent control has something to act on: the mask
// and the glow on, everything else neutral.
pom2::NtscParams base()
{
    pom2::NtscParams p;
    p.brightness = 0.0f; p.contrast = 1.0f; p.saturation = 1.0f; p.hue = 0.0f;
    p.sharpness = 0.5f; p.persistence = 0.0f; p.phosphorGamma = 1.0f;
    p.scanlines = 0.0f; p.barrel = 0.0f; p.centerLighting = 1.0f; p.luminanceGain = 1.0f;
    p.rgbBandwidthMHz = 0.0f;
    p.shadowMask = pom2::NtscParams::ShadowMask::Triad; p.shadowMaskStrength = 0.5f;
    p.bloom = 0.3f; p.bloomRadius = 2.0f; p.bloomThreshold = 0.5f;
    return p;
}

// One render through a FRESH stack (no phosphor history), or two frames —
// `first` then `second` — when the control is the persistence.
std::vector<uint8_t> render(const pom2::NtscParams& p, bool twoFrames = false)
{
    pom2::CrtEffectStack fx;
    if (!fx.initialize()) return {};
    fx.setParams(p);
    upload(picture());
    GLuint out = fx.process(gTex, kSrcW, kSrcH, kDstW, kDstH);
    if (twoFrames) {
        upload(picture(true));   // the picture goes dark: only the afterglow is left
        out = fx.process(gTex, kSrcW, kSrcH, kDstW, kDstH);
    }
    return out ? read(out) : std::vector<uint8_t>{};
}

using Mutate = std::function<void(pom2::NtscParams&)>;

Mutate mutationFor(pom2::crtpanel::Control c)
{
    using C = pom2::crtpanel::Control;
    switch (c) {
        case C::Brightness:     return [](auto& p) { p.brightness = 0.2f; };
        case C::Contrast:       return [](auto& p) { p.contrast = 1.3f; };
        case C::Saturation:     return [](auto& p) { p.saturation = 0.3f; };
        case C::Hue:            return [](auto& p) { p.hue = 0.2f; };
        case C::Sharpness:      return [](auto& p) { p.sharpness = 0.9f; };
        case C::CableBandwidth: return [](auto& p) { p.rgbBandwidthMHz = 3.0f; };
        case C::Scanlines:      return [](auto& p) { p.scanlines = 0.7f; };
        case C::ShadowMask:     return [](auto& p) { p.shadowMask = pom2::NtscParams::ShadowMask::ApertureGrille; };
        case C::MaskStrength:   return [](auto& p) { p.shadowMaskStrength = 1.0f; };
        case C::Curvature:      return [](auto& p) { p.barrel = 0.15f; };
        case C::Vignette:       return [](auto& p) { p.centerLighting = 0.7f; };
        case C::Glow:           return [](auto& p) { p.bloom = 0.8f; };
        case C::GlowRadius:     return [](auto& p) { p.bloomRadius = 5.0f; };
        case C::GlowThreshold:  return [](auto& p) { p.bloomThreshold = 0.1f; };
        case C::Persistence:    return [](auto& p) { p.persistence = 0.8f; };
        case C::PhosphorGamma:  return [](auto& p) { p.phosphorGamma = 1.8f; };
        case C::LuminanceGain:  return [](auto& p) { p.luminanceGain = 1.4f; };
        default:                break;
    }
    return nullptr;
}

const char* nameOf(pom2::crtpanel::Control c)
{
    static const char* const k[] = {
        "Monitor II frame", "PAL monitor", "NTSC monitor", "Cross-colour", "PAL delay line",
        "Crisp TEXT", "MIXED text", "Brightness", "Contrast", "Saturation", "Hue",
        "Sharpness", "Cable bandwidth", "Scanlines", "Shadow mask", "Mask strength",
        "Curvature", "Vignette", "Glow", "Glow radius", "Glow threshold", "Persistence",
        "Phosphor gamma", "Luminance gain",
    };
    static_assert(sizeof k / sizeof k[0] == pom2::crtpanel::kControls, "one name per control");
    return k[static_cast<std::size_t>(c)];
}

}  // namespace

int main()
{
    if (!glfwInit()) {
        std::printf("SKIP: glfwInit failed (no display)\n");
        return 77;
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(64, 64, "crt_glass_knobs", nullptr, nullptr);
    if (!win) {
        std::printf("SKIP: no GL 3.2 context available\n");
        glfwTerminate();
        return 77;
    }
    glfwMakeContextCurrent(win);
    {
        pom2::CrtEffectStack probe;
        if (!probe.initialize()) {
            std::printf("SKIP: CrtEffectStack unavailable (%s)\n", probe.lastError().c_str());
            glfwDestroyWindow(win);
            glfwTerminate();
            return 77;
        }
    }

    std::printf("crt_glass_knobs:\n");
    bool ok = true;
    using namespace pom2::crtpanel;
    // A display mode whose every Picture and Glass control the glass pass
    // reads (no decoder before it): the green monochrome tube.
    Inputs in;
    in.monitor = pom2::crt::Monitor::MonoGreen;
    in.shadowMaskOn = in.glowOn = true;
    const Layout l = layoutFor(in);
    const auto ref = render(base());
    const auto ref2 = render(base(), true);
    if (ref.empty()) { std::printf("FAIL: the glass pass produced nothing\n"); return 1; }
    int counted = 0;
    for (std::size_t i = 0; i < kControls; ++i) {
        const auto c = static_cast<Control>(i);
        const Group g = groupOf(c);
        if ((g != Group::Picture && g != Group::Glass) || !l.live(c)) continue;
        const Mutate m = mutationFor(c);
        if (!m) {
            std::printf("FAIL: %s acts per the policy but has no case here\n", nameOf(c));
            ok = false;
            continue;
        }
        pom2::NtscParams p = base();
        m(p);
        const bool persistence = c == Control::Persistence;
        const auto out = render(p, persistence);
        const bool moved = out != (persistence ? ref2 : ref);
        std::printf("  %-16s %s\n", nameOf(c), moved ? "moves the picture" : "DOES NOT move the picture");
        ok = ok && moved;
        ++counted;
    }
    // Sharpness: both halves of the glass pass's range act.
    {
        pom2::NtscParams soft = base();
        soft.sharpness = 0.1f;
        const bool moved = render(soft) != ref;
        std::printf("  sharpness below 0.5: %s\n", moved ? "softens" : "DOES NOTHING");
        ok = ok && moved;
    }
    // The premise of every comparison above: the pass is deterministic.
    const bool same = render(base()) == ref;
    if (!same) std::printf("FAIL: two renders of one look differ\n");
    ok = ok && same;
    std::printf("  %d Picture/Glass controls checked\n", counted);

    glfwDestroyWindow(win);
    glfwTerminate();
    if (!ok || counted < 17) { std::printf("crt_glass_knobs: FAILED\n"); return 1; }
    std::printf("crt_glass_knobs OK\n");
    return 0;
}
