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

#pragma once

#include "Apple2Display.h"
#include "NtscParams.h"

#include <memory>

namespace pom2 {

class CrtEffectStack;
class NtscPostProcessor;
class Voxel3DRenderer;
struct OrbitCamera;

struct ScreenTexture {
    unsigned int id;
    int width, height;
};

struct ScreenTarget {
    int width, height, frame;
    float deltaSeconds, refreshHz;
};

struct ScreenFrame {
    ScreenTexture colour;  // decoded pixels before scanlines, mask and warp
    unsigned int flat;     // final 2D image, also the fallback if 3D fails
};

struct ScreenRoute {
    bool decodeSignal;
    bool compositeOE;

    // OE applies hue and chroma bandwidth during CPU or GPU demodulation.
    // Avoid applying them twice. Keep all other CRT controls active.
    NtscParams glassParams(NtscParams params) const
    {
        if (compositeOE) {
            params.hue = 0.0f;
            params.sharpness = 0.5f;
        }
        return params;
    }
};

inline ScreenRoute screenRoute(Apple2Display::HiResMode mode, bool signalReady,
                               bool sharpText, bool mixedFramebuffer)
{
    using Mode = Apple2Display::HiResMode;
    const bool gpu = mode == Mode::ColorCompositeOE;
    return {gpu && signalReady && !sharpText && !mixedFramebuffer,
            gpu || mode == Mode::ColorCompositeOECpu};
}

ScreenFrame processScreen(Apple2Display& display, std::unique_ptr<NtscPostProcessor>& ntsc,
                          std::unique_ptr<CrtEffectStack>& crt, bool glassEnabled,
                          ScreenTexture framebuffer, ScreenTarget target);

unsigned int renderVoxelScreen(Voxel3DRenderer& renderer, const OrbitCamera& camera,
                               ScreenTexture colour, int width, int height);

} // namespace pom2
