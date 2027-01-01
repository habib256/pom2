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

#include "ScreenEffects.h"

#include "CrtEffectStack.h"
#include "Mat4.h"
#include "NtscPostProcessor.h"
#include "Voxel3DRenderer.h"

#include "Logger.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>

namespace pom2 {

namespace {
// How long the first use of each shader held the window: seconds where there
// is no GPU, and a bug report then says so.
class FirstUse {
public:
    explicit FirstUse(bool active) : active_(active) {}
    void done(const char* what)
    {
        if (!active_) return;
        glFinish();   // the driver may compile at the first draw
        const auto now = std::chrono::steady_clock::now();
        text_ += std::string(text_.empty() ? "" : ", ") + what + " " + std::to_string(
            std::chrono::duration_cast<std::chrono::milliseconds>(now - from_).count()) + " ms";
        from_ = now;
    }
    ~FirstUse() { if (active_ && !text_.empty()) pom2::log().info("Display", "first use: " + text_); }
private:
    bool active_;
    std::string text_;
    std::chrono::steady_clock::time_point from_ = std::chrono::steady_clock::now();
};
} // namespace

ScreenFrame processScreen(Apple2Display& display, std::unique_ptr<NtscPostProcessor>& ntsc,
                          std::unique_ptr<CrtEffectStack>& crt, bool glassEnabled,
                          ScreenTexture framebuffer, ScreenTarget target)
{
    // Use the uploaded texture's dimensions. A concurrent /screen capture can
    // change the display's live 40/80-column state after the upload.
    auto colour = framebuffer;
    FirstUse colourUse(!ntsc);
    const auto routeForFrame = [&] {
        const bool sharpText = ntsc && ntsc->getParams().textSharp &&
                               display.lastRenderState().textMode;
        return screenRoute(display.getHiResMode(), display.signalProduced(), sharpText,
                           display.mixedCompositeUsesFramebuffer());
    };
    std::unique_lock<std::mutex> lock(display.demodMutex());
    auto route = routeForFrame();
    if (route.decodeSignal) {
        if (!ntsc) ntsc = std::make_unique<NtscPostProcessor>();
        if (!ntsc->available()) {
            // Shader compilation can be slow. Recheck the frame on return
            // in case a capture produced mixed text or replaced the signal.
            lock.unlock();
            ntsc->initialize();
            colourUse.done("colour build");
            lock.lock();
            route = routeForFrame();
        }
        if (route.decodeSignal && ntsc->available()) {
            // The signal pointer and PAL matrix belong to the same render.
            // Keep them protected until the GPU has consumed the buffer.
            float matrix[4]{};
            const bool pal = display.palEncoderMatrix(matrix);
            ntsc->setPalEncoder(pal, matrix);
            const auto decoded = ntsc->process(display.signal(), display.signalWidth(),
                                               display.signalHeight(), display.signalPhaseOffset());
            colourUse.done("colour draw");
            if (decoded) colour = {decoded, ntsc->outputWidth(), ntsc->outputHeight()};
        }
    }
    const double cardDotHz = display.cardDotClockHz();
    lock.unlock();

    // All modes share this pass, including the CPU-patched mixed-mode text
    // band and GPU fallback frames. Persistence must continue on those frames.
    ScreenFrame result{colour, colour.id};
    if (!glassEnabled) return result;
    FirstUse glassUse(!crt);
    if (!crt) crt = std::make_unique<CrtEffectStack>();
    if (!crt->initialize()) return result;
    glassUse.done("glass build");
    crt->setParams(route.glassParams(ntsc ? ntsc->getParams() : NtscParams{}));
    crt->notePassFrame(target.frame);
    crt->setSourceDotClock(cardDotHz);
    crt->setFramePacing(target.deltaSeconds, target.refreshHz);
    const auto out = crt->process(colour.id, colour.width, colour.height, target.width, target.height);
    glassUse.done("glass draw");
    if (out) result.flat = out;
    return result;
}

unsigned int renderVoxelScreen(Voxel3DRenderer& renderer, const OrbitCamera& camera,
                               ScreenTexture colour, int width, int height)
{
    // The demodulator can produce 560 columns from a 280-wide fallback.
    // VidHD repeats each of its 200 lines five times.
    renderer.gridW = std::max(1, colour.width);
    renderer.gridH = std::max(1, colour.height == 1000 ? 200 : colour.height);
#if defined(__EMSCRIPTEN__)
    renderer.gridW = std::min(renderer.gridW, 280);
    renderer.gridH = std::min(renderer.gridH, 200);
#endif
    width = std::max(16, width);
    height = std::max(16, height);
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    return renderer.process(colour.id, width, height, camera.viewProj(aspect));
}

} // namespace pom2
