// Copyright (C) 2026 VERHILLE Arnaud
// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#ifndef POM2_SCREENSHOT_EXPORT_H
#define POM2_SCREENSHOT_EXPORT_H

#include "NtscPostProcessor.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace pom2 {

struct ScreenshotMetadata {
    std::string software;
    std::string machine;
    std::string monitor;
    std::string videoStandard;
    bool crtEnabled = false;
    NtscParams crt;
    /// The two monitor settings that shape the framebuffer before the glass
    /// (BurstMonitor.h): which PAL monitor, how much cross-colour. They mean
    /// something only while the PAL //e colour encoder decodes the picture
    /// (`Apple2Display::palEncoderActive()`): when `palEncoder` is false — an
    /// NTSC machine, a ][+, the //c PAL, a monochrome display mode, RGB through
    /// its card —
    /// both keys are left out of the JSON rather than naming a monitor that
    /// shaped nothing.
    bool palEncoder = false;
    std::string palMonitor = "jvc_tm1010pn";
    float crossColour = 0.5f;
};

// Native, top-down 0xAABBGGRR framebuffer. Alpha is discarded, as in the
// historical PPM capture. PNG iTXt keyword "POM2" holds versioned JSON.
// No GL, machine access or I/O; encode only AFTER releasing machine locks.
bool encodeScreenshotPng(int width, int height, const std::vector<uint32_t>& pixels,
                         const ScreenshotMetadata& metadata,
                         std::vector<uint8_t>& png, std::string& error);

// Uses the per-user screenshots directory supplied by the frontend. Scans
// PNG and legacy PPM names regardless of case, then publishes under a free
// number without replacing another capture.
bool saveScreenshotPng(const std::filesystem::path& directory,
                       int width, int height, const std::vector<uint32_t>& pixels,
                       const ScreenshotMetadata& metadata,
                       std::filesystem::path& savedPath, std::string& error);

} // namespace pom2
#endif
