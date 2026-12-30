// SPDX-License-Identifier: GPL-3.0-or-later
#include "MainWindow.h"
#include "Apple2Display.h"
#include "EmulationController.h"
#include "HgrPaintEditor.h"
#include "Logger.h"
#include "Settings.h"
#include "toolbar/Toolbar_ImGui.h"
#include "Utf8Path.h"
#include "diskcommander/DiskCommander_ImGui.h"

#include <algorithm>
#include <filesystem>
#include <utility>

void MainWindow::renderToolbar()
{
    pom2::Toolbar_ImGui::Snapshot tb;
    const auto mode = controller->getMode();
    tb.isRunning          = (mode == EmulationController::Mode::Running);
    tb.cyclesPerFrame     = controller->getCyclesPerFrame();
    tb.machineCpuHz = controller->machineCpuClockHz();
    tb.timeSeconds = lastFrameTime;
    tb.accelerator = std::find(slotCards.begin(), slotCards.end(), "transwarp") != slotCards.end();
    {
        auto state = controller->lockState();
        tb.accelerator = tb.accelerator || state.memory().cpuSocketAccelerator() != nullptr;
        tb.rewindEnabled = controller->rewind().enabled();
        tb.rewindHasFrames = !controller->rewind().empty();
    }
    tb.videoStandard      = controller->getVideoStandard();
    tb.activeProfile      = activeProfile;
    tb.charRomLocale      = charRomLocale;
    auto isMonoHiRes = [](Apple2Display::HiResMode m) {
        return m == Apple2Display::HiResMode::MonoWhite ||
               m == Apple2Display::HiResMode::MonoGreen ||
               m == Apple2Display::HiResMode::MonoAmber;
    };
    tb.displayIsMono      = isMonoHiRes(display->getHiResMode());
    tb.audioMuted         = controller->audio().isMasterMuted();
#ifndef __EMSCRIPTEN__
    tb.restartShown       = settings->getBool("advanced_tools", false);
#endif

    const auto tr = toolbar->render(tb);
#ifdef __EMSCRIPTEN__
    auto browserResetBoot = [&]() -> bool {
        if (browserResetBootImage_.empty()) return false;
        std::string err;
        if (insertAndBootImage(browserResetBootImage_, err)) {
            tapeStatusMessage = "Boot: " + browserResetBootImage_;
            tapeStatusUntil = lastFrameTime + 3.0;
        } else {
            tapeStatusMessage = "Boot failed: " + err;
            tapeStatusUntil = lastFrameTime + 5.0;
        }
        return true;
    };
#endif
    if (tr.requestRestart) restartOnNewestDisks();
    if (tr.requestColdBoot) {
#ifdef __EMSCRIPTEN__
        if (!browserResetBoot())
#endif
        controller->coldBoot();
    }
    if (tr.requestSoftReset) {
#ifdef __EMSCRIPTEN__
        if (!browserResetBoot())
#endif
        controller->softReset();
    }
    if (tr.requestHardReset)       controller->hardReset();
    if (tr.requestPauseToggle) {
        toggleMachinePause();
    }
    if (tr.requestStep)            controller->requestStep();
    if (tr.requestScreenshot)      saveScreenshot();
    if (tr.setCyclesPerFrame > 0)
        controller->setCyclesPerFrame(tr.setCyclesPerFrame);
    if (tr.setProfileRequested)    applyProfile(tr.setProfile);
    // Same entry point as F10 and the View menu item, so the three
    // routes into kiosk cannot drift apart.
    if (tr.requestKioskToggle)      toggleKioskMode();
    if (tr.requestMuteToggle)
        controller->audio().setMasterMuted(!controller->audio().isMasterMuted());
    if (tr.requestAbout)            showAbout = true;
    if (tr.requestMonoColorToggle) {
        // Flip color ↔ monochrome, remembering each side's submode so a
        // round-trip restores the user's exact choice. Persisted via the
        // dtor's hi_res_mode write, like the View menu picks.
        const auto curHi = display->getHiResMode();
        if (isMonoHiRes(curHi)) {
            lastMonoHiResMode_ = curHi;
            display->setHiResModeSynced(lastColorHiResMode_);
        } else {
            lastColorHiResMode_ = curHi;
            display->setHiResModeSynced(lastMonoHiResMode_);
        }
        // The Paint editor's canvas goes the same way (not just flips:
        // its own View ▸ Colour may have put it out of step).
        hgrPaintEditor->setColour(isMonoHiRes(curHi));
    }
    if (tr.setCharRomRequested) switchToolbarCharRom(tr.setCharRomLocale);

    // Hold-to-rewind from either input source: F6 outside Disk Commander or
    // the toolbar's rewind button (held this frame). One edge-tracker.
    const bool rewindKey = ImGui::IsKeyDown(ImGuiKey_F6) && !diskCommander_->hasFocus();
    driveRewindHold(!diskSwapHold_ && (rewindKey || tr.requestRewindHeld));
}

void MainWindow::switchToolbarCharRom(pom2::CharRomLocale wanted)
{
    // Hot swap: Memory::loadCharRom rewrites the csbits table
    // in place; Apple2Display re-reads `mem.charRom()` on every
    // frame so the new glyphs show up at the next render. No
    // cold reset needed.
    // Taken only once loaded: a missing file must not rename the set shown.
    const bool byProfile = wanted == pom2::CharRomLocale::ProfileDefault;
    // What the profile starts with, rebuilt 1983 set included.
    pom2::ProfileCharRom own = byProfile ? pom2::loadProfileCharRom(activeProfile)
                                         : pom2::loadCatalogCharRom(pom2::charRomEntry(wanted));
    const std::string newPath = own.path;
    namespace fs = std::filesystem;
    if (!newPath.empty() && fs::exists(pom2::fsPath(newPath))) {
        // The lock scope ends at `loadCharRom`. `settings->save()`
        // is a write + fsync + rename — hundreds of microseconds to
        // tens of milliseconds — and stateMutex is taken by the CPU
        // worker every 4096-cycle chunk AND by this very thread to
        // paint the next frame, so holding it across the commit
        // freezes machine and window together. Same shape as
        // StorageCoordinator::ejectDiskII: mutate under the lock,
        // persist outside it.
        // The file is read BEFORE the lock too (bug hunt 2026-12-09):
        // only the swap of finished bytes happens under it.
        bool loaded = false;
        if (!own.bytes.empty()) {
            auto st = controller->lockState();
            loaded = st.memory().loadCharRom(
                own.bytes, newPath.c_str(), pom2::charRomBank(wanted));
        } else {
            pom2::log().warn("CharRom", pom2::charRomPresent(pom2::charRomEntry(wanted))
                ? "not a 2, 4 or 8 KB character set" : "the Enhanced //e's set, which this one needs, is missing");
        }
        if (loaded) {
            charRomLocale = wanted;
            charRomPath = newPath;
            settings->setString("char_rom_locale",
                pom2::charRomLocaleKey(charRomLocale));
            settings->save();
            pom2::log().info("CharRom",
                std::string("Switched to ") + newPath);
        } else {
            pom2::log().warn("CharRom",
                std::string("loadCharRom failed for ") + newPath);
        }
    } else {
        pom2::log().warn("CharRom",
            std::string("Selected ROM missing: ") +
            (newPath.empty() ? "(no path)" : newPath));
    }
}
