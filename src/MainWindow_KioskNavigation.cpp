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

#include "MainWindow.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "JoystickInput.h"
#include "Memory.h"
#include "Utf8Path.h"
#include "kiosk/KioskNavigation.h"
#include "imgui.h"
#include <GLFW/glfw3.h>

#include <algorithm>
#include <filesystem>
#include <string>

void MainWindow::openKioskStartMenu()
{
    kioskMenuOpen_ = true;
    kioskPage_     = KioskPage::List;
    kioskZone_     = KioskZone::Games;
    kioskActSel_   = 0;
    kioskRescanDisks();
}

void MainWindow::kioskActivateFocused()
{
    // Games dispatches to the mount or boot path for the selected image.
    if (kioskZone_ == KioskZone::Games) {
        kioskMountSelected();
        return;
    }

    // ACTIONS zone → 0 Restart · 1 Keyboard · 2 ROM folders ·
    //                3 Exit kiosk · 4 Quit.
    switch (kioskActSel_) {
        case 0: {   // Restart — reboot on whatever disk is now in the drive
            DiskIICard* boot = kioskBootDiskCard();
            kioskSetPaused(false);          // let the worker run for the boot
            // What is being played: a hard disk or a 3.5" game booted from
            // elsewhere than the Disk II (-1: the //c+'s own drive).
            if (kioskBootSlot_ > 0)               controller->bootFromSlot(kioskBootSlot_);
            else if (boot && kioskBootSlot_ == 0) controller->bootFromSlot(boot->getSlot());
            else                                  controller->coldBoot();
            controller->setMode(EmulationController::Mode::Running);
            kioskMenuOpen_ = false;
            break;
        }
        case 1:     // Keyboard band — live keys to the running game
            kioskPage_   = KioskPage::Keys;
            kioskKeySel_ = 0;
            kioskSetPaused(false);          // game keeps running under the band
            break;
        case 2:     // ROM folders manager
            // No prune here: a folder on a stick or share not mounted right
            // now stays listed (the scan skips it) until the user removes it.
            kioskRomDirSel_ = 0;
            kioskPage_      = KioskPage::RomDirs;
            break;
        case 3:     // Back to the windowed GUI — machine keeps running
                    // (setKioskModeRuntime closes the menu and un-pauses).
            setKioskModeRuntime(false);
            break;
        case 4:     // Quit — ask for confirmation first
            kioskPage_ = KioskPage::Quit;
            break;
    }
}

void MainWindow::kioskInjectSelectedKey()
{
    if (kioskKeySel_ < 0 || kioskKeySel_ >= pom2::kiosk::keyCount) return;
    // The band leaves the machine running, so the latch is read live by the
    // program. queueKey masks to 7 bits and sets the strobe like the hardware.
    controller->memory().queueKey(pom2::kiosk::keys[kioskKeySel_].ascii);
    kioskStatus_ = std::string("Sent ") + pom2::kiosk::keys[kioskKeySel_].label;
}

void MainWindow::kioskSetPaused(bool want)
{
    if (want == kioskPausedByMenu_) return;
    if (want) {
        // Remember whether the machine was ALREADY stopped (user paused it
        // from the GUI toolbar before entering kiosk, or it never started).
        // Without this, closing the menu resumed a machine the user had
        // deliberately paused — the menu's pause is not ours to undo when
        // it was a no-op in the first place.
        kioskPauseWasAlreadyStopped_ =
            controller->getMode() != EmulationController::Mode::Running;
    } else if (kioskPauseWasAlreadyStopped_) {
        kioskPausedByMenu_ = false;      // give the pause back to the user
        return;
    }
    if (!want) {
        // Resuming: while Stopped, the audio thread kept advancing the
        // speaker's reconstruction cursor over silence, so it now sits far
        // ahead of the (frozen) production. Flush it — otherwise the catch-up
        // logic would swallow the game's first sounds for ~the pause duration.
        controller->speaker().reset();
    }
    controller->setMode(want ? EmulationController::Mode::Stopped
                             : EmulationController::Mode::Running);
    kioskPausedByMenu_ = want;
}

void MainWindow::updateKioskMenu()
{
    // Load the persisted extra ROM folders once (feeds the disk scan below).
    if (!kioskRomDirsLoaded_) { kioskLoadRomDirs(); kioskRomDirsLoaded_ = true; }

    // The pad was already polled this frame (pollJoystickAndPushToMemory).
    const JoystickInput::UiNav nav = joystick->uiNav();

    // Keyboard fallbacks work even when the controller isn't a recognized
    // GLFW gamepad (so the gamepad-mapped buttons never fire). They mirror
    // the pad: F1/Start opens the Start menu, Shift+F2/Select the keyboard band,
    // arrows move, Enter validates, Esc goes back.
    //
    // F1, NOT F10: F10 is the global full-screen ⇄ windowed toggle, so
    // using it here meant entering kiosk ALSO opened this menu in the same
    // frame (onKey runs during glfwPollEvents, before render) — the user
    // asked for the game to go full-screen, not for a menu.
    const ImGuiIO& keys = ImGui::GetIO();
    const bool unmodified = !keys.KeyAlt && !keys.KeyCtrl && !keys.KeyShift && !keys.KeySuper;
    const bool eStart = nav.menu || (unmodified && ImGui::IsKeyPressed(ImGuiKey_F1, false));
    const bool eSelect = nav.select || (keys.KeyShift && !keys.KeyAlt && !keys.KeyCtrl &&
        !keys.KeySuper && ImGui::IsKeyPressed(ImGuiKey_F2, false));
    const bool eConfirm = nav.confirm ||
        (!ImGui::GetIO().KeyAlt && ImGui::IsKeyPressed(ImGuiKey_Enter, false));
    const bool eCancel  = nav.cancel  || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    // Left/right zone-swap is a one-shot edge (never auto-repeats).
    const bool eLeft    = nav.left    || ImGui::IsKeyPressed(ImGuiKey_LeftArrow,  false);
    const bool eRight   = nav.right   || ImGui::IsKeyPressed(ImGuiKey_RightArrow, false);

    // ── SELECT: open/close the keyboard band directly, even mid-game ─────
    // (Back/Select toggles the live keyboard without pausing).
    if (eSelect) {
        if (kioskMenuOpen_ && kioskPage_ == KioskPage::Keys) {
            kioskMenuOpen_ = false;
        } else {
            kioskMenuOpen_ = true;
            kioskPage_     = KioskPage::Keys;
            kioskKeySel_   = 0;
            kioskStatus_.clear();
        }
    }

    // ── START: open/close the Start menu ────────────────────────────────
    if (eStart) {
        if (kioskMenuOpen_ && kioskPage_ != KioskPage::Keys) kioskMenuOpen_ = false;
        else openKioskStartMenu();
    }

    // Pause the machine on every Start-menu page, but NOT the keyboard band
    // (its keys must reach a running game). Closed menu → running.
    const bool wantPause = kioskMenuOpen_ && kioskPage_ != KioskPage::Keys;
    kioskSetPaused(wantPause);
    // Re-park if something else resumed the worker behind the open menu
    // (e.g. an F6 hold released across the menu-open frame ends in
    // rewindEndAndResume → Mode::Running); kioskSetPaused alone early-outs
    // because kioskPausedByMenu_ still says "paused".
    if (wantPause && controller->getMode() != EmulationController::Mode::Stopped)
        controller->setMode(EmulationController::Mode::Stopped);

    if (!kioskMenuOpen_) return;

    // ── Temporal auto-repeat for held directions (400ms delay, 150ms rate) ──
    // The paused loop runs unthrottled, so a per-frame step would be
    // unaimable; gate held-direction steps on the wall clock instead (host
    // UI, outside the machine: the menu's own cursor — a key it sends INTO
    // the machine is one press, and the machine repeats held keys itself on
    // its own clock, Keyboard.h § Auto-repeat). Edge
    // presses from the keyboard already single-step via IsKeyPressed below,
    // so `step` covers the *held* pad/keys case only.
    const bool upHeld   = nav.upHeld   || ImGui::IsKeyDown(ImGuiKey_UpArrow);
    const bool downHeld = nav.downHeld || ImGui::IsKeyDown(ImGuiKey_DownArrow);
    const bool leftHeld = nav.leftHeld || ImGui::IsKeyDown(ImGuiKey_LeftArrow);
    const bool rightHeld= nav.rightHeld|| ImGui::IsKeyDown(ImGuiKey_RightArrow);
    const bool pgUpHeld = nav.pageUpHeld  || ImGui::IsKeyDown(ImGuiKey_PageUp);
    const bool pgDnHeld = nav.pageDownHeld|| ImGui::IsKeyDown(ImGuiKey_PageDown);
    const bool navHeld  = upHeld || downHeld || leftHeld || rightHeld ||
                          pgUpHeld || pgDnHeld;
    const double tNow = ImGui::GetTime();
    bool step = false;
    if (navHeld) {
        if (!kioskNavHeld_) { step = true; kioskNavHeld_ = true; kioskNavNextT_ = tNow + 0.40; }
        else if (tNow >= kioskNavNextT_) { step = true; kioskNavNextT_ = tNow + 0.15; }
    } else {
        kioskNavHeld_ = false;
    }
    // Resolve directional intents: a fresh keyboard edge OR a repeat `step`.
    const bool up    = ImGui::IsKeyPressed(ImGuiKey_UpArrow,   false) || (step && upHeld);
    const bool down  = ImGui::IsKeyPressed(ImGuiKey_DownArrow, false) || (step && downHeld);
    const bool left  = step && leftHeld;   // (edge handled separately below)
    const bool right = step && rightHeld;
    const bool pgUp  = ImGui::IsKeyPressed(ImGuiKey_PageUp,   false) || (step && pgUpHeld);
    const bool pgDn  = ImGui::IsKeyPressed(ImGuiKey_PageDown, false) || (step && pgDnHeld);

    const int vertical = down ? 1 : (up ? -1 : 0);
    switch (kioskPage_) {

    case KioskPage::Quit:
        if (eConfirm) { if (window) glfwSetWindowShouldClose(window, 1); kioskMenuOpen_ = false; }
        if (eCancel)  kioskPage_ = KioskPage::List;
        break;

    case KioskPage::Keys: {
        const int horizontal = (right || eRight) ? 1 : ((left || eLeft) ? -1 : 0);
        kioskKeySel_ = pom2::kiosk::moveKey(kioskKeySel_, vertical, horizontal);
        if (eConfirm) kioskInjectSelectedKey();   // send key, band stays open
        if (eCancel)  kioskMenuOpen_ = false;      // (B) close → resume game
        break;
    }

    case KioskPage::RomDirs: {
        const int total = 1 + int(kioskRomDirs_.size());   // [0]=ADD, [1..]=folders
        kioskRomDirSel_ = pom2::kiosk::moveSelection(kioskRomDirSel_, total, vertical);
        if (eConfirm) {
            if (kioskRomDirSel_ == 0) {                     // + ADD → browser
                namespace fs = std::filesystem;
                std::error_code ec;
                fs::path start = (!kioskRomDirs_.empty() &&
                                  fs::is_directory(pom2::fsPath(kioskRomDirs_.back()), ec))
                                     ? pom2::fsPath(kioskRomDirs_.back())
                                     : fs::current_path(ec);
                fs::path abs = fs::absolute(start, ec);
                kioskBrowseDir_ = pom2::utf8((ec ? start : abs).lexically_normal());
                kioskComputeShortcuts();
                kioskScanBrowse(kioskBrowseDir_);
                kioskPage_ = KioskPage::Browse;
            } else {                                        // remove this folder
                const int idx = kioskRomDirSel_ - 1;
                if (idx >= 0 && idx < int(kioskRomDirs_.size()))
                    kioskRomDirs_.erase(kioskRomDirs_.begin() + idx);
                kioskSaveRomDirs();
                if (kioskRomDirSel_ > int(kioskRomDirs_.size()))
                    kioskRomDirSel_ = int(kioskRomDirs_.size());
            }
        }
        if (eCancel) {
            kioskPage_ = KioskPage::List;
            kioskZone_ = KioskZone::Actions;
            kioskRescanDisks();   // pick up folders added/removed just now
        }
        break;
    }

    case KioskPage::Browse: {
        const int nShort = int(kioskBrowseShortcutPaths_.size());
        const int total  = 2 + nShort + int(kioskBrowseSubdirs_.size());
        kioskBrowseSel_ = pom2::kiosk::moveSelection(kioskBrowseSel_, total, vertical);
        if (eConfirm) {
            if (kioskBrowseSel_ == 0) {                     // USE THIS FOLDER
                if (std::find(kioskRomDirs_.begin(), kioskRomDirs_.end(), kioskBrowseDir_)
                        == kioskRomDirs_.end())
                    kioskRomDirs_.push_back(kioskBrowseDir_);
                kioskSaveRomDirs();
                kioskRomDirSel_ = 0;
                kioskPage_ = KioskPage::RomDirs;
            } else {
                if (kioskBrowseSel_ == 1) { // .. parent
                    const auto path = pom2::fsPath(kioskBrowseDir_);
                    if (path.has_parent_path()) kioskBrowseDir_ = pom2::utf8(path.parent_path());
                } else if (kioskBrowseSel_ < 2 + nShort) {
                    kioskBrowseDir_ = kioskBrowseShortcutPaths_[kioskBrowseSel_ - 2];
                } else {
                    kioskBrowseDir_ = kioskBrowseSubdirs_[kioskBrowseSel_ - 2 - nShort];
                }
                kioskScanBrowse(kioskBrowseDir_);
            }
        }
        if (eCancel) kioskPage_ = KioskPage::RomDirs;
        break;
    }

    case KioskPage::List: default: {
        const int nd = int(kioskDiskPaths_.size());
        // LEFT/RIGHT (edge) swaps focus between the GAMES and ACTIONS zones.
        if (eLeft || eRight)
            kioskZone_ = (kioskZone_ == KioskZone::Games) ? KioskZone::Actions
                                                          : KioskZone::Games;
        if (kioskZone_ == KioskZone::Games) {
            constexpr int page = 10;
            const int delta = vertical ? vertical : (pgDn ? page : (pgUp ? -page : 0));
            kioskDiskSel_ = pom2::kiosk::moveSelection(kioskDiskSel_, nd, delta);
        } else {
            kioskActSel_ = pom2::kiosk::moveSelection(kioskActSel_, kKioskActionCount, vertical);
        }
        if (eConfirm) kioskActivateFocused();
        if (eCancel)  kioskMenuOpen_ = false;               // (B) resume game
        break;
    }
    }

    // A close on any page must let the machine run again.
    if (!kioskMenuOpen_) kioskSetPaused(false);
}
