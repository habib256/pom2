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
#include "AudioDevice.h"
#include "CassetteDevice.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "IconsFontAwesome6.h"
#include "ImageWriter.h"
#include "Memory.h"
#include "MouseCoordinator.h"
#include "MountableMediaCard.h"
#include "Pom2Theme.h"
#include "PrinterCoordinator.h"
#include "PrinterMechanism.h"
#include "SlotBus.h"
#include "StorageCoordinator.h"
#include "SystemProfile.h"
#include "Utf8Path.h"
#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

// Everything past the machine/mode/graphics group is optional and dropped
// when the window is too narrow.
void MainWindow::renderStatusBar()
{
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float height = ImGui::GetFrameHeight();
    // NoDocking: the status bar is chrome. Without it a dragged panel can be
    // dropped into the one-line strip at the bottom of the screen.
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoDocking |
                                   ImGuiWindowFlags_MenuBar;
    if (ImGui::BeginViewportSideBar("##StatusBar", vp, ImGuiDir_Down,
                                    height, flags)) {
        if (ImGui::BeginMenuBar()) {
            const pom2::Palette& pal = pom2::palette();
            const auto  u32   = ImGui::ColorConvertU32ToFloat4;
            // Width unit: everything below budgets in ems so the drop-when-
            // narrow logic survives the UI zoom.
            const float em    = ImGui::GetFontSize();
            auto roomFor = [&](float ems) {
                return ImGui::GetContentRegionAvail().x > ems * em;
            };

            const auto mode = controller->getMode();
            const char* modeStr = "?";
            ImU32       modeCol = pal.textDim;
            switch (mode) {
                case EmulationController::Mode::Running:
                    modeStr = "RUN";  modeCol = pal.ok;   break;
                case EmulationController::Mode::Stopped:
                    modeStr = "STOP"; modeCol = pal.warn; break;
                case EmulationController::Mode::Step:
                    modeStr = "STEP"; modeCol = pal.info; break;
            }
            // Under the lock: this is live soft-switch state the worker
            // rewrites as the guest flips $C050-$C057, and it is copied out
            // as a struct, so an unlocked read can straddle a change.
            Memory::DisplayState state;
            { auto st = controller->lockState(); state = st.memory().getDisplayState(); }
            const char* gfx = state.textMode ? "TEXT"
                            : state.hiRes    ? (state.mixedMode ? "HGR+TXT" : "HGR")
                                             : (state.mixedMode ? "LGR+TXT" : "LGR");
            const auto& cfg = pom2::profileConfig(activeProfile);

            // ── Machine · mode · graphics (always shown) ─────────────────
            ImGui::TextColored(u32(pal.textDim), "%.*s",
                               static_cast<int>(cfg.displayName.size()),
                               cfg.displayName.data());
            pom2::verticalRule();
            ImGui::TextColored(u32(modeCol), "%s", modeStr);
            pom2::verticalRule();
            ImGui::TextColored(u32(pal.textDim), "%s", gfx);
            // Host input recording / playback (File menu).
            switch (controller->inputJournalMode()) {
                case EmulationController::InputJournalMode::Recording:
                    pom2::verticalRule();
                    ImGui::TextColored(u32(pal.danger), ICON_FA_CIRCLE " REC");
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Recording host input - File > Stop recording input");
                    break;
                case EmulationController::InputJournalMode::Playing:
                    pom2::verticalRule();
                    ImGui::TextColored(u32(pal.info), ICON_FA_PLAY " PLAY");
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Playing a recording of host input: the keyboard and\nthe mouse are not heard until it ends.");
                    break;
                default: break;
            }

            // ── Mounted media, every bay, each with its own access LED ───
            // Walked off the SlotBus: the named card aliases remember only one
            // card per kind. Order is the Drives rack's (`renderDriveRackWindow`,
            // the //e slot scan): slot 7 down to 1, drives/bays ascending,
            // so the layout does not reshuffle as drives spin up.
            // Entries that do not fit are dropped silently.
            //
            // LEDs differ on purpose: a Disk II lights on real spindle motion,
            // a block device has no mechanics and bleeds off an activity
            // counter (`Block512Backing::isBusy`, `bayInfo().busy`).
            //
            // Snapshot BY VALUE under `stateMutex`, unlock, then draw:
            // `getDiskPath()` returns a reference into live `DiskImage` state
            // that the AI server's HTTP thread rewrites, and holding the
            // non-recursive mutex across ImGui calls can deadlock (ImGui
            // callbacks can re-enter host code).
            struct MediaRow {
                bool        active = false;
                const char* icon   = nullptr;
                std::string label;
                std::string tip;
                // Identity, so a click on the chip can act on the exact bay
                // it names. `index` is the Disk II drive or the media bay;
                // `slot < 0` is a //c+ on-board Sony mechanism (no slot
                // card owns it) and `index` is then its drive number.
                int         slot   = 0;
                int         index  = 0;
                bool        diskII = false;
                bool        dirty  = false;   // unsaved changes pending
            };
            std::vector<MediaRow> mediaRows;
            auto baseName = [](const std::string& p) {
                return pom2::utf8(pom2::fsPath(p).filename());
            };
            // The //c+'s Sony mechanisms (internal, then the connected
            // externals) lead, as they do in the Drives rack: they are not
            // slot-card bays, so the bus walk below never sees them. Taken
            // BEFORE the state lock — `captureDisk35` takes it itself and it
            // is non-recursive.
            if (activeProfile == pom2::SystemProfile::AppleIIcPlus) {
                const auto sony =
                    storageCoordinator_->captureDisk35(*controller, true);
                for (int drv = 0; drv < 3; ++drv) {
                    const auto& info = sony.drives[drv];
                    if (!info.connected || !info.loaded || info.path.empty())
                        continue;
                    const std::string where =
                        drv == 0 ? std::string("Internal")
                                 : "External " + std::to_string(drv);
                    mediaRows.push_back(
                        { info.motorOn, ICON_FA_FLOPPY_DISK,
                          baseName(info.path),
                          "Apple 3.5\" · " + where + " — track " +
                              std::to_string(info.track) + "\n" + info.path,
                          /*slot=*/-1, drv, /*diskII=*/false,
                          info.hasUnsavedChanges });
                }
            }
            {
                auto st = controller->lockState();
                for (int slot = 7; slot >= 1; --slot) {
                    SlotPeripheral* per =
                        st.memory().slotBus().peripheral(slot);
                    if (!per) continue;

                    if (auto* d2 = dynamic_cast<DiskIICard*>(per)) {
                        for (int drv = 0; drv < 2; ++drv) {
                            if (!d2->isDiskLoaded(drv)) continue;
                            // Only the SELECTED drive's motor turns: a Disk II
                            // controller drives one spindle at a time.
                            const bool spinning =
                                d2->isMotorOn() && d2->getActiveDrive() == drv;
                            const std::string path = d2->getDiskPath(drv);
                            mediaRows.push_back(
                                { spinning, ICON_FA_FLOPPY_DISK,
                                  baseName(path),
                                  "Slot " + std::to_string(d2->getSlot()) +
                                      ", drive " + std::to_string(drv + 1) +
                                      " — track " +
                                      std::to_string(d2->getCurrentTrack(drv)) +
                                      "\n" + path,
                                  d2->getSlot(), drv, /*diskII=*/true,
                                  d2->hasUnsavedChanges(drv) });
                        }
                        continue;
                    }

                    // Everything else that can hold an image advertises bays,
                    // each with its own activity (a SmartPort's two units
                    // light independently).
                    auto* media = dynamic_cast<pom2::MountableMediaCard*>(per);
                    if (!media) continue;

                    for (int bay = 0; bay < media->bayCount(); ++bay) {
                        const pom2::MediaBayInfo info = media->bayInfo(bay);
                        if (!info.loaded || info.path.empty()) continue;
                        std::string tip = "Slot " + std::to_string(slot);
                        if (media->bayCount() > 1)
                            tip += ", bay " + std::to_string(bay + 1);
                        if (!info.kindLabel.empty())
                            tip += " — " + info.kindLabel;
                        tip += "\n" + info.path;
                        mediaRows.push_back({ info.busy, ICON_FA_HARD_DRIVE,
                                              baseName(info.path),
                                              std::move(tip),
                                              slot, bay, /*diskII=*/false,
                                              info.hasUnsavedChanges });
                    }
                }
            }
            {
                const float lineH = ImGui::GetFrameHeight();
                int rowIdx = 0;
                for (const MediaRow& row : mediaRows) {
                    // 6 ems of chrome (rule + dot + icon + padding) plus the
                    // label itself, measured rather than guessed so a long
                    // filename cannot push the row off the end of the bar.
                    const float need =
                        6.0f * em + ImGui::CalcTextSize(row.label.c_str()).x;
                    if (ImGui::GetContentRegionAvail().x <= need) break;
                    ImGui::PushID(rowIdx++);
                    pom2::verticalRule();
                    pom2::indicatorDot(row.active, pal.warn, 4.0f, lineH);
                    // A control: it brightens on hover to say so. A REAL item
                    // (InvisibleButton) answers hover, tooltip and click alike;
                    // IsMouseHoveringRect is not z-order aware and would light
                    // the chip through anything drawn over it, its own eject
                    // popup included.
                    const std::string chip =
                        std::string(row.icon) + " " + row.label;
                    const ImVec2 chipSz  = ImGui::CalcTextSize(chip.c_str());
                    const ImVec2 chipPos = ImGui::GetCursorScreenPos();
                    ImGui::InvisibleButton(
                        "##chip", ImVec2(ImMax(chipSz.x, 1.0f), lineH));
                    const bool hot = ImGui::IsItemHovered();
                    ImGui::GetWindowDrawList()->AddText(
                        ImVec2(chipPos.x,
                               chipPos.y + (lineH - chipSz.y) * 0.5f),
                        hot ? pal.accent
                            : (row.active ? pal.text : pal.textDim),
                        chip.c_str());
                    if (hot)
                        ImGui::SetTooltip("%s\n\nClick to eject.",
                                          row.tip.c_str());
                    // A menu rather than eject-on-click: on such small targets
                    // an accidental click would pull a disk out from under a
                    // running program.
                    if (ImGui::IsItemClicked()) ImGui::OpenPopup("##ejectmenu");
                    if (ImGui::BeginPopup("##ejectmenu")) {
                        ImGui::TextDisabled("%s", row.tip.c_str());
                        ImGui::Separator();
                        if (row.dirty)
                            ImGui::TextColored(
                                u32(pal.warn),
                                "Unsaved changes: ejecting writes them to the image\n"
                                "first. If that fails, the disk stays in the drive.");
                        if (ImGui::MenuItem(ICON_FA_EJECT " Eject"))
                            ejectMediaBay(row.slot, row.index, row.diskII);
                        ImGui::EndPopup();
                    }
                    ImGui::PopID();
                }
            }

            // ── Mouse capture ────────────────────────────────────────────
            // The ONLY capture indicator: what a user looks for when the
            // pointer "disappeared".
            if (mouseGrabbed_ && roomFor(9.0f)) {
                pom2::verticalRule();
                ImGui::TextColored(u32(pal.accent),
                                   ICON_FA_ARROW_POINTER " GRAB");
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(
                        "The host pointer is captured and feeding the Mouse\n"
                        "Card: motion no longer stops at the edge of the\n"
                        "screen widget, and the OS cursor is hidden.\n"
                        "Ctrl+Alt+G or a middle click gives it back.");
                // The way out, written in the bar for a while after the
                // capture: a user who cannot find their pointer cannot hover
                // for the tooltip above.
                if (lastFrameTime < mouseGrabHintUntil_ && roomFor(30.0f)) {
                    ImGui::SameLine();
                    ImGui::TextColored(u32(pal.textDim),
                                       ICON_FA_ARROW_RIGHT
                                       " Ctrl+Alt+G or middle click to release");
                }
            } else if (!mouseGrabbed_ && screenHovered_ && !mouseAbsoluteActive_ &&
                       mouseCoordinator_->capture().plugged() && roomFor(30.0f)) {
                // The capture hint lives here, not on the screen, where a
                // caption is noise over a running game.
                // `screenHovered_` is ImGui's z-order-aware verdict from
                // renderScreenWindow(), which runs earlier this frame. Gated
                // on a plugged card: `shouldToggleGrab` refuses without one.
                pom2::verticalRule();
                ImGui::TextColored(u32(pal.textDim),
                                   ICON_FA_ARROW_POINTER
                                   " Ctrl+Alt+G or middle click to capture");
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(
                        "The Mouse Card is a relative device: uncaptured, "
                        "your pointer\nstops at the edge of the screen "
                        "widget while the guest cursor\nstill has clamp "
                        "window left, and the two drift apart.\n"
                        "Capturing hides the OS cursor and feeds every delta "
                        "to the guest.");
            }

            // ── Host caps-lock ───────────────────────────────────────────
            // Explains the classic "the game ignores my keys" report.
            if (hostCapsLock_ && roomFor(8.0f)) {
                pom2::verticalRule();
                ImGui::TextColored(u32(pal.warn), ICON_FA_KEYBOARD " CAPS");
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(
                        "Host caps-lock is on — every letter reaches the\n"
                        "Apple II as uppercase. Harmless on II/II+ (which\n"
                        "are uppercase-only) but breaks lowercase input on\n"
                        "//e and //c software.");
            }

            // Visible without the paper tray open: at 250 cps of the machine's
            // time a page takes minutes at x1, and with the real handshake the
            // guest is frozen meanwhile, which reads as a hung emulator.
            bool printing = false;
            size_t printQueue = 0;
            if (auto* mech = printerCoordinator_->mechanism(); mech && imageWriter) {
                auto lk = mech->lock();   // the CPU thread drives it (PrinterMechanism.h)
                printing = imageWriter->busy();
                printQueue = imageWriter->pendingBytes();
            }
            if (printing) {
                const bool waiting =
                    printerBackPressure &&
                    printerCoordinator_->captureHost(*controller).grapplerBusy;
                pom2::verticalRule();
                ImGui::TextColored(u32(pal.warn),
                                   ICON_FA_PRINT " printing %zu B%s",
                                   printQueue,
                                   waiting ? " (Apple II waiting)" : "");
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(
                        "The ImageWriter is still laying this job down at "
                        "its real speed, in the machine's time (faster at x2,\n"
                        "stopped while paused). Devices → Printers & serial → ImageWriter II to "
                        "watch the sheet, or \"Print now\" to skip the wait.");
            }

            // Transient status messages (disk load, boot, other), right-aligned.
            if (!tapeStatusMessage.empty() && lastFrameTime < tapeStatusUntil) {
                const float msgW = ImGui::CalcTextSize(
                    tapeStatusMessage.c_str()).x;
                const float avail = ImGui::GetContentRegionAvail().x;
                if (avail > msgW) {
                    ImGui::SameLine(0.0f, avail - msgW);
                } else {
                    ImGui::SameLine();
                }
                ImGui::TextColored(
                    ImGui::ColorConvertU32ToFloat4(pom2::palette().accent),
                    "%s", tapeStatusMessage.c_str());
            }
            ImGui::EndMenuBar();
        }
    }
    ImGui::End();
}
