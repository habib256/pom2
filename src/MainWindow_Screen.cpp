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

// MainWindow_Screen — the emulated screen: uploading the framebuffer to a GL
// texture, drawing it (aspect, integer scaling, the CRT/NTSC pipelines, the
// 3D voxel view) and saving a screenshot of it.
//
// This is the one place in the frontend that touches GL directly outside the
// effect stacks. `drawScreenImage` is also where `screenHovered_` is
// captured, which the Mouse Card grab policy reads — see the note on
// `mouseGrabContext` in MainWindow_Input.cpp for why hover and not rect
// containment.

#include "MainWindow.h"

#include "Apple2Display.h"
#include "BrowserFiles.h"
#include "BurstMonitor.h"
#include "ScreenshotExport.h"
#include "CrtPresets.h"
#include "SystemProfile.h"
#include "Version.h"
#include "CrtEffectStack.h"
#include "EmulationController.h"
#include "IconsFontAwesome6.h"
#include "Logger.h"
#include "Memory.h"
#include "NtscPostProcessor.h"
#include "PinchZoom_ImGui.h"
#include "Pom2GL.h"
#include "Pom2Theme.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "Voxel3DRenderer.h"

#include "imgui.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

void MainWindow::saveScreenshot()
{
    // Snapshot the framebuffer under BOTH locks. stateMutex keeps the
    // renderer from resizing the buffer mid-copy; demodMutex is what makes
    // `pixels()` safe — on ColorCompositeOE it lazily runs
    // finishPendingCpuDemod() → renderCompositeOeCpu(), a ~1-2 ms pass that
    // WRITES frame80, and the AI control server's /screen.ppm handler runs
    // the identical demod on its own thread holding only demodMutex. Lock
    // order stateMutex → demodMutex, never the other way (Apple2Display.h).
    syncCrtMonitor();
    pom2::ScreenshotMetadata metadata;
    metadata.software = "POM2 " POM2_VERSION_STRING;
    metadata.machine = std::string(pom2::profileKey(activeProfile));
    if (crtMonitor_ >= 0 && crtMonitor_ < int(pom2::crt::kMonitors))
        metadata.monitor = pom2::crt::monitorKey(static_cast<pom2::crt::Monitor>(crtMonitor_));
    metadata.crtEnabled = crtEffectsEnabled;
    if (ntscFx) metadata.crt = ntscFx->getParams();
    int w = 0, h = 0;
    std::vector<uint32_t> pixels;
    {
        std::lock_guard<std::mutex> lk(controller->stateMutex());
        std::lock_guard<std::mutex> demodLk(display->demodMutex());
        metadata.videoStandard = controller->memory().videoStandard() ==
            VideoStandard::PAL ? "PAL" : "NTSC";
        // The PAL monitor settings shape the picture only while the PAL //e
        // encoder decodes it through a composite colour pipeline (an NTSC
        // machine, a ][+, the //c PAL, a mono mode, RGB through its card: no); otherwise the
        // metadata leaves them out.
        metadata.palEncoder = display->palEncoderActive() &&
                              display->compositeColourPipeline();
        if (metadata.palEncoder) {
            metadata.palMonitor  = pom2::palMonitorKey(static_cast<pom2::PalMonitor>(display->palMonitor()));
            metadata.crossColour = display->crossColour();
        }
        display->demodCompositeForCapture();
        w = display->width();
        h = display->height();
        const uint32_t* src = display->pixels();
        pixels.assign(src, src + w * h);
    }

    // Compression and file I/O happen only after both machine locks are released.
    std::filesystem::path out;
    std::string error;
    if (!pom2::saveScreenshotPng(pom2::userDataDir() / "screenshots", w, h,
                                pixels, metadata, out, error)) {
        tapeStatusMessage = "Screenshot: " + error;
        tapeStatusUntil = lastFrameTime + 3.0;
        pom2::log().warn("Screenshot", tapeStatusMessage);
        return;
    }

    pom2::log().info("Screenshot", "wrote " + pom2::utf8(out) +
                     " (" + std::to_string(w) + "x" + std::to_string(h) + ")");
    tapeStatusMessage = "Screenshot: " + pom2::utf8(out);
#ifdef __EMSCRIPTEN__
    // userDataDir() is MEMFS in the browser: the file vanishes on reload and
    // its path means nothing to the visitor, who was told it was written
    // (WASM-4, bug hunt 2026-11-01 round 3). Hand it over as a download.
    {
        std::string derr;
        tapeStatusMessage = pom2::downloadBrowserFile(pom2::utf8(out), pom2::utf8(out.filename()), derr)
            ? "Screenshot downloaded: " + pom2::utf8(out.filename())
            : "Screenshot: " + derr;
    }
#endif
    tapeStatusUntil   = lastFrameTime + 3.0;
}

void MainWindow::uploadScreenTexture()
{
    // Once per UI frame, whoever asks first. The Apple II Screen window asks
    // when it is visible; the Screen Inspector asks too, because docked as a
    // tab in the SAME group it hides that window, and a display nobody
    // renders is a frozen picture (seen 2026-11-25, the Debug layout).
    if (screenRenderedFrame_ == ImGui::GetFrameCount()) return;
    screenRenderedFrame_ = ImGui::GetFrameCount();
    if (screenTexture == 0) {
        glGenTextures(1, &screenTexture);
        glBindTexture(GL_TEXTURE_2D, screenTexture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        // Initial allocation matches the 280-wide buffer; the real
        // dimensions are set after the first display->render() below.
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA,
                     Apple2Display::kWidth, Apple2Display::kHeight,
                     0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        screenTextureWidth  = Apple2Display::kWidth;
        screenTextureHeight = Apple2Display::kHeight;
    }

    // Mirror the live demod knobs into the display BEFORE render() so the
    // OE-CPU demod (and the OE-GPU mixed-frame CPU demod band) track the
    // CRT-Settings sliders exactly like the GPU shader — hue / sharpness /
    // PAL / textSharp used to be GPU-only and silently dead on the CPU path.
    Apple2Display::OeDemodParams dp;
    if (ntscFx) {
        const pom2::NtscParams& np = ntscFx->getParams();
        dp.hue       = np.hue;
        dp.sharpness = np.sharpness;
        dp.palMode   = np.palMode;
        dp.textSharp = np.textSharp;
        dp.mixedText = np.mixedText;
    }

    // demodMutex covers render + demod + upload: the AI control server's
    // /screen handler runs the same render/demod/pixels phases on its own
    // thread, and the two used to race over frame/frame80/signalBuf with
    // no shared lock at all. stateMutex covers only render() (the
    // guest-RAM snapshot) so the CPU worker still isn't stalled by the
    // ~1-2 ms demod. Lock order: stateMutex → demodMutex, never nested
    // the other way.
    std::unique_lock<std::mutex> demodLk(display->demodMutex(),
                                         std::defer_lock);
    {
        // Render under stateMutex so we get a consistent snapshot of RAM
        // (otherwise the CPU may be mid-frame with the text screen half
        // updated, producing tearing).
        auto st = controller->lockState();
        demodLk.lock();
        // Published UNDER demodMutex, not before it: the AI control server's
        // /screen handler runs the identical OE-CPU demod on its own thread
        // and reads these knobs while it walks the scanlines, so an unlocked
        // write could change hue / textSharp between two bands of the SAME
        // captured frame. Still ahead of render(), which is what the
        // ordering above is about.
        display->setOeDemodParams(dp);
        display->setMachineRunning(controller->getMode() == EmulationController::Mode::Running);
        display->render(st.memory());
    }
    display->finishPendingCpuDemod();

    const int w = display->width();
    const int h = display->height();
    glBindTexture(GL_TEXTURE_2D, screenTexture);
    if (w != screenTextureWidth || h != screenTextureHeight) {
        // 80-col toggled — reallocate. glTexImage2D releases the previous
        // storage, so we don't leak GL memory across mode switches.
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, display->pixels());
        screenTextureWidth  = w;
        screenTextureHeight = h;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h,
                        GL_RGBA, GL_UNSIGNED_BYTE, display->pixels());
    }
}

void MainWindow::renderScreenWindow()
{
    // Default startup layout. Native keeps room for the Disk Library column;
    // WASM starts with only menu + toolbar + Apple II Screen + status bar.
    // `FirstUseEver` only applies on a fresh install — once the user
    // moves / resizes the window their imgui.ini takes over.
#ifdef __EMSCRIPTEN__
    ImGui::SetNextWindowPos (ImVec2(5,    56),  ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(1115, 760), ImGuiCond_FirstUseEver);
#else
    ImGui::SetNextWindowPos (ImVec2(5,    90),  ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(1115, 745), ImGuiCond_FirstUseEver);
#endif

    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 255));
    // `NoMove` so ImGui's default "drag-from-anywhere" doesn't eat
    // click-and-drag gestures inside the screen (Mouse Card games like
    // A2Desktop need them to reach the guest). `NoCollapse` so a
    // double-click on the title bar doesn't accidentally collapse the
    // window — a single concern at a time. We restore the title-bar
    // drag manually below.
    const ImGuiWindowFlags screenFlags =
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
    // The Apple II Screen is the tab shown at startup and after a card's
    // monitor joins it as a tab (MainWindow_CardMonitor.cpp): focus it for
    // a couple of frames, the time ImGui takes to select a newly docked tab.
    // No close button (p_open = nullptr): it is always there.
    if (focusScreenFrames_ > 0) {
        ImGui::SetNextWindowFocus();
        --focusScreenFrames_;
    }
    if (ImGui::Begin("Apple II Screen", nullptr, screenFlags)) {
        screenDockId_ = ImGui::GetWindowDockID();
        // ── Manual title-bar drag ─────────────────────────────────────
        // Compute the title bar rect from the public Begin geometry
        // (window pos + size + frame height). When the user clicks
        // inside that strip we latch `screenDraggingByTitleBar`; on
        // every subsequent frame we apply `io.MouseDelta` until the
        // button is released. `IsAnyItemActive()` guards against
        // claiming a click that another widget already consumed (e.g.
        // any future title-bar button).
        //
        // Skipped entirely while DOCKED: a docked window has no title bar of
        // its own (it's a tab in the host node) and its position is owned by
        // the dock node. Left enabled, the rect we compute lands on the dock
        // node's tab bar and `SetWindowPos` fights the node every frame —
        // the screen jitters and the tab won't drag out.
        if (!ImGui::IsWindowDocked()) {
            const ImVec2 wp = ImGui::GetWindowPos();
            const ImVec2 ws = ImGui::GetWindowSize();
            const float  th = ImGui::GetFrameHeight();
            const ImVec2 m  = ImGui::GetIO().MousePos;
            const bool overTitleBar =
                (m.x >= wp.x && m.x <= wp.x + ws.x &&
                 m.y >= wp.y && m.y <= wp.y + th);
            // Do not start dragging when another foreground window covers
            // this title-bar rectangle. ImGui's normal move handling already
            // gives that front window priority; the Apple II Screen's manual
            // title drag must obey the same z-order rule.
            const bool screenWindowHovered = ImGui::IsWindowHovered();
            if (screenWindowHovered && overTitleBar &&
                ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                !ImGui::IsAnyItemActive()) {
                screenDraggingByTitleBar = true;
            }
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                screenDraggingByTitleBar = false;
            }
            if (screenDraggingByTitleBar) {
                const ImVec2 d = ImGui::GetIO().MouseDelta;
                if (d.x != 0.0f || d.y != 0.0f) {
                    ImGui::SetWindowPos(ImVec2(wp.x + d.x, wp.y + d.y));
                }
            }
        }

        drawScreenImage();
    }
    ImGui::End();
    ImGui::PopStyleColor();
}

void MainWindow::drawScreenImage()
{
    // Keep the framebuffer current for capture/debugging even when setup UI
    // replaces its on-screen presentation.
    syncCrtMonitor();
    uploadScreenTexture();
    if (!romLoaded_) {
        // This is host UI, not guest pixels: no mouse-card mapping, capture,
        // voxel navigation or CRT post-effects while setup controls own it.
        screenHovered_ = false;
        mouseAbsoluteActive_ = false;
        screenRectMin = screenRectMax = ImVec2(0, 0);
        if (mouseGrabbed_) setMouseGrab(false);
        renderMissingFirmwareNotice();
        return;
    }

    // OpenEmulator-style composite path: when the user selected
    // ColorCompositeOE AND Apple2Display produced a 14.318 MHz signal
    // this frame, lazily spin up the NTSC shader and run a single pass
    // that consumes the signal texture and writes an RGBA output we
    // hand to ImGui::Image. The first call compiles the shader; if
    // anything fails (driver lacking GL 3.x, shader compile error, …)
    // we fall back to the regular `screenTexture` for the rest of the
    // session — no crashes, no flicker, just the existing LUT view.
    unsigned int presentTex = screenTexture;
    // The 3D voxel view must sample the decoded COLOUR image, NEVER the CRT
    // glass — scanlines / shadow-mask / barrel warp would bake into the cube
    // grid. Track that tap point separately: it follows the colour pipeline
    // (NTSC demod, OE or otherwise) but stops *before* CrtEffectStack. For all
    // non-OE-GPU modes the colour image already lives in `screenTexture`; the
    // OE-GPU branch below redirects it to the demod output.
    unsigned int voxelSrcTex = screenTexture;
    // ...and ITS dimensions, which are NOT always the framebuffer's. The voxel
    // shader maps cell (cx,cy) to uv = (cx+0.5)/gridW, so the grid has to be
    // the pixel size of the texture it is handed or it samples a subset of the
    // columns. In the OE-GPU branch below the tap becomes the demod output,
    // which is ALWAYS 560 wide (Apple2Display::kSignalWidth) even while
    // `screenTexture` holds the 280-wide LUT fallback for a 40-col HGR /
    // lo-res frame — grid 280 over a 560-wide texture reads only the odd
    // columns and throws half the picture away, the exact "half-res sampling
    // visibly lost detail" the grid sizing exists to avoid. 0 = "same as the
    // framebuffer".
    int voxelSrcW = 0, voxelSrcH = 0;
    // Sharp-text override: when the user wants legible text under the
    // composite mode, skip the shader for TEXT scanlines and let the
    // crisp RGB framebuffer go straight to ImGui. Full-screen text uses
    // textSharp; mixed HGR/lo-res/DHGR keeps the demod on the graphics
    // band only — the bottom 4 text rows are patched in frame80 as
    // white/black after demod (mixedCompositeUsesFramebuffer).
    // Use the soft-switch snapshot the render() above actually consumed —
    // re-polling Memory::getDisplayState() here raced the CPU worker (it may
    // have advanced past the rendered frame between the two), flashing one
    // LUT-fallback frame on a text↔graphics switch.
    //
    // Every one of these is written by Apple2Display::render(), and the AI
    // control server's /screen handler runs render() on ITS OWN thread. Read
    // one at a time outside the lock they had no consistency at all: the
    // branch below could take `lastRenderState()` from the UI's frame and
    // `signalProduced()` / `mixedCompositeUsesFramebuffer()` from the
    // capture's, and present a signal texture the flags said was not there.
    // One acquisition, all four values, then work with the locals.
    Memory::DisplayState displayState{};
    bool signalReady    = false;
    bool mixedFbPresent = false;
    Apple2Display::HiResMode hiResMode = Apple2Display::HiResMode::ColorNTSC;
    {
        std::lock_guard<std::mutex> demodLk(display->demodMutex());
        displayState   = display->lastRenderState();
        signalReady    = display->signalProduced();
        mixedFbPresent = display->mixedCompositeUsesFramebuffer();
        hiResMode      = display->getHiResMode();
    }
    // The framebuffer dimensions come from the TEXTURE we just uploaded, not
    // from a fresh display->width() — the capture thread can flip 40/80
    // columns between the upload and here, and the CRT stack would then be
    // told its source is 560 wide while `screenTexture` holds 280.
    const int fbW = screenTextureWidth;
    const int fbH = screenTextureHeight;
    const bool oeGpuMode = hiResMode == Apple2Display::HiResMode::ColorCompositeOE;
    const bool oeCpuMode = hiResMode == Apple2Display::HiResMode::ColorCompositeOECpu;
    const bool oeMode    = oeGpuMode;
    const bool oeFamily  = oeGpuMode || oeCpuMode;
    const bool wantSharpText = ntscFx && ntscFx->getParams().textSharp
                            && displayState.textMode;

    // Compute the on-screen target size up-front so the CRT effect pass can
    // render at the widget's size in ImGui units rather than the source's.
    // That is what lets the scanline / shadow-mask patterns be sampled
    // finely enough to analytically anti-alias (no barrel-warp moiré). The
    // blit below is 1:1 where those units are physical pixels (a
    // standard-density screen; Windows and X11 at any scale); on a 2x
    // screen under macOS or Wayland they are points and ImGui stretches the
    // result 2x, and in the browser the compositor stretches the canvas —
    // see CrtEffectStack::process in CrtEffectStack.h. Same aspect modes as
    // the final blit below, which reuses `avail` / `size`.
    const float W = static_cast<float>(Apple2Display::kWidth);
    const float H = static_cast<float>(Apple2Display::kHeight);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const unsigned int bezel = monitorArtworkEnabled && !show(pom2::PanelId::Voxel)
        ? retroArtwork_.monitor() : 0;
    // SVG opening: (41,40), 608x432, inside a 690x512 case.
    // Reserve the case margins before choosing the picture/CRT resolution.
    // A card's border (a VidHD's $C034, followed line by line) is a band
    // around the picture, as thick as the card says (CardVideoSource::
    // borderGeometry: the VidHD's 10 or 6 bus cycles a side), reserved
    // before the picture is sized. Not under the monitor artwork.
    const Apple2Display::CardBorderRows borderRows =
        bezel ? Apple2Display::CardBorderRows{} : display->cardBorderRows();
    const bool border = borderRows.any && borderRows.rows > 0;
    const ImVec2 borderFrac = border ? ImVec2(borderRows.geometry.side, borderRows.geometry.top)
                                     : ImVec2(0.0f, 0.0f);
    const ImVec2 pictureAvail = bezel
        ? ImVec2(avail.x * 608.0f / 690.0f, avail.y * 432.0f / 512.0f)
        : ImVec2(avail.x / (1.0f + 2.0f * borderFrac.x),
                 avail.y / (1.0f + 2.0f * borderFrac.y));
    ImVec2 size;
    switch (aspectMode) {
        case AspectMode::Crt43: {
            float h = std::min(pictureAvail.y, pictureAvail.x * 3.0f / 4.0f);
            h = std::max(h, H);
            size = ImVec2(h * 4.0f / 3.0f, h);
            break;
        }
        case AspectMode::Measured: {
            // Same shape as Crt43, but at the ratio a ruler finds on a
            // correctly adjusted monitor instead of the raster's 4:3 — see
            // `measuredWindowAspect` for the derivation and for which
            // half of it is Sather's and which is POM2's.
            const float r = measuredWindowAspect(controller->getVideoStandard());
            float h = std::min(pictureAvail.y, pictureAvail.x / r);
            h = std::max(h, H);
            size = ImVec2(h * r, h);
            break;
        }
        case AspectMode::Integer: {
            float s = std::max(1.0f, std::floor(std::min(pictureAvail.x / W, pictureAvail.y / H)));
            size = ImVec2(W * s, H * s);
            break;
        }
        case AspectMode::Square:
        default: {
            float s = std::max(1.0f, std::min(pictureAvail.x / W, pictureAvail.y / H));
            size = ImVec2(W * s, H * s);
            break;
        }
    }
    const int dstW = std::max(1, static_cast<int>(size.x + 0.5f));
    const int dstH = std::max(1, static_cast<int>(size.y + 0.5f));

    if (oeMode && signalReady && !wantSharpText && !mixedFbPresent) {
        if (!ntscFx) ntscFx = std::make_unique<pom2::NtscPostProcessor>();
        if (!ntscFx->available() && !ntscFx->initialize()) {
            // initialize() already logged the failure. Stop trying so
            // we don't spam the log every frame.
        }
        if (ntscFx->available()) {
            // Phase 4 final: NtscPostProcessor is now demod-only (colour
            // recovery). The CRT glass (scanlines / mask / barrel /
            // persistence / BCS) lives in the shared CrtEffectStack, so OE
            // chains into it just like every other mode — one effects
            // implementation. As on every other mode, the glass runs only
            // while the CRT effects switch is on (crtEffectsEnabled, below).
            unsigned int demod = 0;
            {
                // demodMutex: `signal()` hands the shader a raw pointer into
                // signalBuf, which the AI control server's /screen handler
                // rewrites via display->render() on its own thread. Without
                // the lock the upload can read a half-rewritten field (one
                // torn frame). uploadScreenTexture() released the lock
                // before returning, so this is a fresh acquisition, not a
                // nesting; scoped tight so the CRT stack below runs unlocked.
                std::lock_guard<std::mutex> demodLk(display->demodMutex());
                {
                    // A PAL //e's own colour encoder (PalColourEncoder.h),
                    // as the frame just rendered says.
                    float em[4];
                    const bool palEnc = display->palEncoderMatrix(em);
                    ntscFx->setPalEncoder(palEnc, em);
                }
                demod = ntscFx->process(
                    display->signal(),
                    display->signalWidth(),
                    display->signalHeight(),
                    display->signalPhaseOffset());
            }
            if (demod != 0) {
                presentTex = demod;
                voxelSrcTex = demod;   // colour image, pre-CRT-glass (3D tap)
                voxelSrcW   = ntscFx->outputWidth();
                voxelSrcH   = ntscFx->outputHeight();
                // CRT glass only when the master toggle is on (top of the CRT
                // Settings window); otherwise present the raw demod output.
                if (crtEffectsEnabled) {
                    if (!crtFx) crtFx = std::make_unique<pom2::CrtEffectStack>();
                    if (!crtFx->available()) crtFx->initialize();
                    if (crtFx->available()) {
                        // The OE demod shader already applied hue + chroma-
                        // bandwidth sharpness; zero hue and neutralise sharpness
                        // here so the shared stack doesn't rotate the chroma or
                        // sharpen a second time (0.5 = the stack's neutral pass).
                        pom2::NtscParams crtP = ntscFx->getParams();
                        crtP.hue       = 0.0f;
                        crtP.sharpness = 0.5f;
                        crtFx->setParams(crtP);
                        crtFx->notePassFrame(ImGui::GetFrameCount());
                        crtFx->setFramePacing(ImGui::GetIO().DeltaTime,   // CrtEffectStack.h crtRetention
                            float(pom2VideoTiming(controller->getVideoStandard()).refreshHz));
                        const unsigned int out = crtFx->process(
                            demod, ntscFx->outputWidth(), ntscFx->outputHeight(),
                            dstW, dstH);
                        if (out != 0) presentTex = out;
                    }
                }
            }
        }
    }

    // OE CPU demod writes frame80 → screenTexture; the OE-GPU fallbacks
    // (mixed graphics+text frame, sharp text, shader unavailable, demod
    // failure) also still present screenTexture at this point. Give ALL of
    // them the same CRT glass — gating on oeCpuMode alone made scanlines /
    // mask / persistence vanish on exactly the mixed frames (score bands,
    // menus, BASIC) and pop back on full-screen graphics, with a stale-
    // persistence ghost on re-entry. `presentTex == screenTexture` is
    // precisely "no OE branch above produced a processed texture".
    if (oeFamily && crtEffectsEnabled && presentTex == screenTexture) {
        if (!crtFx) crtFx = std::make_unique<pom2::CrtEffectStack>();
        if (!crtFx->available()) crtFx->initialize();
        if (crtFx->available()) {
            // Neutralise the demod-stage knobs, same as the GPU branch above:
            // the OE-CPU demod (and the mixed-frame CPU demod band) now
            // applies hue + chroma-bandwidth sharpness itself via
            // setOeDemodParams, so the stack must not rotate the chroma or
            // sharpen a second time. (The only frames reaching here without
            // a demod are crisp B/W text — hue is a no-op on grays — and the
            // shader-unavailable LUT fallback, a documented degraded path.)
            pom2::NtscParams crtP = ntscFx ? ntscFx->getParams() : pom2::NtscParams{};
            crtP.hue       = 0.0f;
            crtP.sharpness = 0.5f;
            crtFx->setParams(crtP);
            crtFx->notePassFrame(ImGui::GetFrameCount());
            crtFx->setFramePacing(ImGui::GetIO().DeltaTime,   // CrtEffectStack.h crtRetention
                float(pom2VideoTiming(controller->getVideoStandard()).refreshHz));
            const unsigned int out = crtFx->process(
                presentTex, fbW, fbH, dstW, dstH);
            if (out != 0) presentTex = out;
        }
    }

    // Universal CRT effect stack (Phase 3): for every NON-OE colour mode,
    // run the framebuffer through the shared scanline / mask / barrel /
    // persistence / BCS pass so those effects work on Color NTSC, Mono,
    // Chat Mauve and AppleWin too. OE GPU and OE CPU share one CRT branch
    // (demod hue/sharpness applied by their demod stage — neutralised there).
    if (!oeFamily && crtEffectsEnabled) {
        if (!crtFx) crtFx = std::make_unique<pom2::CrtEffectStack>();
        if (!crtFx->available()) crtFx->initialize();
        if (crtFx->available()) {
            // One CRT Settings panel drives both processors: mirror the
            // NtscParams the user edits there. Here the stack reads hue and
            // sharpness too (a rotation and an unsharp mask on RGB); the PAL
            // delay line and the crisp-text flags are the renderer's
            // (setOeDemodParams, uploadScreenTexture).
            if (ntscFx) crtFx->setParams(ntscFx->getParams());
            crtFx->notePassFrame(ImGui::GetFrameCount());
            crtFx->setFramePacing(ImGui::GetIO().DeltaTime,   // CrtEffectStack.h crtRetention
                float(pom2VideoTiming(controller->getVideoStandard()).refreshHz));
            const unsigned int out = crtFx->process(
                presentTex, fbW, fbH, dstW, dstH);
            if (out != 0) presentTex = out;
        }
    }

    // 3D voxel view: rebuild the decoded COLOUR image (`voxelSrcTex`, the tap
    // taken before CrtEffectStack — so the cubes never inherit scanlines / mask
    // / barrel) as an upright 4:3 slab of equal-depth cubes (MicroM8 "Voxel
    // Cube"), viewed by the orbit camera. Renders at the on-screen size so the
    // aspect is exact; replaces the flat blit (CRT glass computed above is
    // discarded when the 3D view wins). Falls back to the flat texture if the
    // GL renderer can't initialise.
    if (show(pom2::PanelId::Voxel)) {
        if (!voxel3d_) voxel3d_ = std::make_unique<pom2::Voxel3DRenderer>();
        // One voxel per live Apple II pixel (280 or 560 × 192; a card's
        // picture has its own size, a VidHD's 200 lines drawn 5 high) so the cube grid
        // captures the full image — half-res sampling visibly lost detail.
        voxel3d_->gridW = std::max(1, voxelSrcW > 0 ? voxelSrcW : fbW);
        voxel3d_->gridH = std::max(1, voxelSrcH > 0 ? voxelSrcH : fbH);
        if (voxel3d_->gridH == 1000) voxel3d_->gridH = 200;
#if defined(__EMSCRIPTEN__)
        // Perf guard: halve the 560-wide DHGR/80-col geometry on the browser so
        // the cube count stays near the comfortable HGR 280×192 (~54k); the FBO
        // supersample is likewise capped in Voxel3DRenderer::process.
        if (voxel3d_->gridW > 280) voxel3d_->gridW = 280;
        if (voxel3d_->gridH > 200) voxel3d_->gridH = 200;
#endif
        const int vw = std::max(16, static_cast<int>(size.x));
        const int vh = std::max(16, static_cast<int>(size.y));
        const float aspect = static_cast<float>(vw) / static_cast<float>(vh);
        const unsigned int out =
            voxel3d_->process(voxelSrcTex, vw, vh, voxelCam_.viewProj(aspect));
        if (out != 0) presentTex = out;
    }

    // Scale to the content region, then centre (letterbox on a wider/taller
    // region, e.g. a kiosk viewport). `avail` / `size` were computed up-front
    // (above) so the CRT effect pass could render at this exact resolution.
    // The 280×192 active area drove a 4:3 CRT, so its pixels are not square —
    // three presentation modes:
    //   Square  — 1:1 logical pixels (280:192 ≈ 1.46); crisp; never < 1×.
    //   Crt43   — stretch the active area to a true 4:3 frame (real-monitor
    //             shape); fills the region, letterboxed.
    //   Integer — Square snapped to an integer multiple (no fractional-scale
    //             shimmer); never < 1×.
    //
    // NONE OF THE THREE IS THE SHAPE SATHER MEASURES, and that is worth
    // saying rather than leaving `Crt43` to imply otherwise. The 4:3 is the
    // CRT's whole raster; the Apple does not fill it. `Understanding the
    // Apple II` (1983) § ASPECT RATIO IN THE APPLE DISPLAY, ch. 8: NTSC
    // displays 53.6 µs of a 63.6 µs line (84.3 %) and 242.5 of 262.5 lines
    // (92.4 %), so a 4:3 raster means HD/VD = 1.46; the Apple displays "560
    // out of 912 14M periods" (61.4 %) and 192 of 262 lines (73.3 %), giving
    //     (.614 HD)/(.733 VD) = .888 × 1.46 = 1.225
    // — "the display window is 1.225 times as wide as it is high". So the lit
    // rectangle on a correctly adjusted monitor is NARROWER than 4:3, and its
    // pixels are about 0.84 as wide as they are tall. `Crt43` over-stretches
    // it by ~8.8 % and `Square` by ~19 %.
    //
    // Hence the fourth mode, `Measured`, added 2026-11-01. It is NOT the
    // default: 4:3 is what every other emulator and every screenshot people
    // compare against uses, so the shape stays an explicit choice. And it
    // follows the video standard rather than being a constant, because on
    // PAL the same derivation gives ~1.51 — a PAL Apple puts 192 lines in a
    // 312-line field, which is why European machines showed those deep top
    // and bottom borders. See `measuredWindowAspect` for which half of that
    // is Sather's and which is POM2's own.
    ImVec2 cur = ImGui::GetCursorPos();
    const ImVec2 bodySize = bezel
        ? ImVec2(size.x * 690.0f / 608.0f, size.y * 512.0f / 432.0f) : size;
    const ImVec2 margin = bezel
        ? ImVec2(size.x * 41.0f / 608.0f, size.y * 40.0f / 432.0f) : ImVec2(0, 0);
    ImGui::SetCursorPos(ImVec2(
        cur.x + std::max(0.0f, (avail.x - bodySize.x) * 0.5f) + margin.x,
        cur.y + std::max(0.0f, (avail.y - bodySize.y) * 0.5f) + margin.y));

    if (border) {
        // Top and bottom bands in the colour above / below the picture, the
        // sides line by line in runs of one colour; a line with no colour is
        // the card's black.
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImVec2 band(size.x * borderFrac.x, size.y * borderFrac.y);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const auto col = [](uint32_t c) { return c ? c : 0xFF000000u; };
        dl->AddRectFilled(ImVec2(at.x - band.x, at.y - band.y),
                          ImVec2(at.x + size.x + band.x, at.y), col(borderRows.top));
        dl->AddRectFilled(ImVec2(at.x - band.x, at.y + size.y),
                          ImVec2(at.x + size.x + band.x, at.y + size.y + band.y), col(borderRows.bottom));
        const float lineH = size.y / static_cast<float>(borderRows.rows);
        for (int y = 0; y < borderRows.rows;) {
            const uint32_t c = borderRows.line[static_cast<std::size_t>(y)];
            int run = y + 1;
            while (run < borderRows.rows && borderRows.line[static_cast<std::size_t>(run)] == c) ++run;
            const float y0 = at.y + lineH * static_cast<float>(y), y1 = at.y + lineH * static_cast<float>(run);
            dl->AddRectFilled(ImVec2(at.x - band.x, y0), ImVec2(at.x, y1), col(c));
            dl->AddRectFilled(ImVec2(at.x + size.x, y0), ImVec2(at.x + size.x + band.x, y1), col(c));
            y = run;
        }
    }
    ImGui::Image(static_cast<ImTextureID>(presentTex), size);
    // Capture the screen widget's screen-space rect so the GLFW
    // cursor-pos callback (Phase 5) can map a host position onto Apple
    // pixels. The rect answers "*where* in the screen", never "is the
    // screen the one being pointed at" — see screenHovered_ below.
    screenRectMin = ImGui::GetItemRectMin();
    screenRectMax = ImGui::GetItemRectMax();
    // ...and ImGui's own z-order aware verdict on whether the pointer is
    // actually on the screen widget, which is what decides *ownership* of a
    // click (mouseGrabContext). Unlike the rect, this is false while a
    // dropdown, popup or panel is drawn over the screen, so a click aimed at
    // an open menu no longer doubles as a click into the guest — nor as the
    // capturing press that would steal the pointer behind that menu.
    // Recomputed every frame; renderFrame clears it first so a collapsed or
    // hidden screen window cannot leave a stale `true` behind.
    const bool screenHovered = ImGui::IsItemHovered();
    screenHovered_ = screenHovered;
    // A button held on the screen is the guest's (the mouse as a fire button,
    // MousePaddleButtons.h): ImGui would claim the keyboard for as long, and
    // the keys typed while firing were lost.
    if (screenHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) screenPressHeld_ = true;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) screenPressHeld_ = false;
    if (screenPressHeld_) ImGui::SetNextFrameWantCaptureKeyboard(false);
    // Absolute cursor sync, once per frame as well as per pointer event:
    // a push is skipped while the previous one is still in flight, and on
    // the //c that lasts several frames, so the last move before the
    // pointer comes to rest would otherwise never land. While the sync owns
    // the cursor the guest cursor IS the pointer — hide the host one over
    // the screen, as other emulators do, instead of showing two arrows.
    if (screenHovered && !mouseGrabbed_ && mouseInited)
        (void)syncMouseAbsolute(lastMouseHostX, lastMouseHostY);
    else if (!screenHovered)
        mouseAbsoluteActive_ = false;
    if (screenHovered && !mouseGrabbed_ && mouseAbsoluteActive_) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_None);
        hostCursorWanted_ = true;
    }
    if (screenHovered && !mouseGrabbed_ &&
        ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        const float height = screenRectMax.y - screenRectMin.y;
        if (height > 0.0f) {
            const int row = static_cast<int>(
                (ImGui::GetMousePos().y - screenRectMin.y) * 24.0f / height);
            activateFujiNetConfigHost(row);
        }
    }
    if (bezel) {
        const ImVec2 bodyMin(screenRectMin.x - margin.x, screenRectMin.y - margin.y);
        ImGui::GetWindowDrawList()->AddImage(static_cast<ImTextureID>(bezel),
            bodyMin, ImVec2(bodyMin.x + bodySize.x, bodyMin.y + bodySize.y));
        // Reserve the bottom case margin without making it a guest target.
        ImGui::SetCursorPos(ImVec2(cur.x, cur.y + std::max(0.0f,
            (avail.y - bodySize.y) * 0.5f) + bodySize.y));
        ImGui::Dummy(ImVec2(bodySize.x, 0));
    }

    // 3D voxel view camera: left-drag orbits, middle-drag strafes (pan),
    // wheel zooms (MicroM8-style). All reference the Image item above
    // (IsItemHovered), so this must stay right after it. Mutates the
    // persistent `voxelCam_` the renderer reads.
    if (show(pom2::PanelId::Voxel) && screenHovered) {
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
            const ImVec2 d = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f);
            ImGui::ResetMouseDragDelta(ImGuiMouseButton_Left);
            voxelCam_.azimuth   += d.x * 0.008f;
            voxelCam_.elevation += d.y * 0.008f;
            const float lim = 1.5f;   // ~86°: stay off the lookAt up-vector poles
            voxelCam_.elevation = std::clamp(voxelCam_.elevation, -lim, lim);
        }
        // Middle-drag = pan/strafe. Scale to world-units-per-pixel at the
        // target plane so the grab tracks the cursor 1:1, and grab the scene
        // (drag right → scene follows right → camera slides left).
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) {
            const ImVec2 d = ImGui::GetMouseDragDelta(ImGuiMouseButton_Middle, 0.0f);
            ImGui::ResetMouseDragDelta(ImGuiMouseButton_Middle);
            const float k = 2.0f * voxelCam_.distance *
                            std::tan(voxelCam_.fovY * 0.5f) /
                            std::max(1.0f, size.y);
            voxelCam_.pan(-d.x * k, d.y * k);
        }
        const float wheel = ImGui::GetIO().MouseWheel;
        if (wheel != 0.0f)
            voxelCam_.distance =
                std::clamp(voxelCam_.distance * std::pow(0.9f, wheel), 0.6f, 20.0f);
    }
    // Two-finger pinch (and Ctrl+wheel, PinchZoom.h): a dolly by the
    // gesture's factor — fingers apart bring the slab closer. Outside the
    // hover test above: a touch screen's focal point is between the fingers,
    // not under a pointer. A smart magnify puts the camera back at its
    // default distance.
    if (show(pom2::PanelId::Voxel)) {
        pom2::pinch::Gesture pg;
        if (pom2::pinchZoomTake(screenRectMin, screenRectMax, pg))
            voxelCam_.distance = pg.fit ? pom2::OrbitCamera{}.distance
                : std::clamp(voxelCam_.distance / pg.factor(), 0.6f, 20.0f);
    }

}
