// SPDX-License-Identifier: GPL-3.0-or-later
// "Restart when a disk is rebuilt" (File menu, --watch-disks): the policy is
// RebuiltDiskWatch.h; this is its clock, its setting and its message.
#include "MainWindow.h"
#include "EmulationController.h"
#include "Logger.h"
#include "MediaSource.h"
#include "Settings.h"
#include "imgui.h"

namespace { constexpr char kKey[] = "restart_on_rebuilt_disk"; }

void MainWindow::renderRebuiltDiskMenuItem()
{
#ifndef __EMSCRIPTEN__
    bool on = rebuiltDiskForced_ || settings->getBool(kKey, false);
    if (ImGui::MenuItem("Restart when a disk is rebuilt", nullptr, &on)) {
        settings->setBool(kKey, on);
        rebuiltDiskForced_ = false;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("For writing Apple II programs. When your assembler or another tool rewrites\n"
                          "the image of a disk in a drive, POM2 puts the new version in that drive\n"
                          "and restarts on it. Breakpoints and symbols stay.");
#endif
}

void MainWindow::pollRebuiltDisks()
{
#ifndef __EMSCRIPTEN__
    if (!rebuiltDiskForced_ && !settings->getBool(kKey, false)) {
        rebuiltDisks_.reset();
        return;
    }
    if (kiosk_.open()) return;   // the menu holds the machine: after it
    // RebuiltDiskWatch counts its waits in these polls.
    constexpr double kPollSeconds = 0.25;
    if (lastFrameTime < rebuiltDiskNextPoll_) return;
    rebuiltDiskNextPoll_ = lastFrameTime + kPollSeconds;
    const auto rebuilt = rebuiltDisks_.poll(pom2::mountedImageLocations(*controller));
    if (rebuilt.empty() || !romLoaded_) return;
    std::string error;
    const bool ok = pom2::restartOnRebuiltDisks(*controller, *settings, *storageCoordinator_, rebuilt, error);
    const std::string name = pom2::mediaDisplayName(rebuilt.front().image());
    tapeStatusMessage = ok ? "Rebuilt: " + name + " - restarted" : "Rebuilt disk not mounted: " + error;
    tapeStatusUntil = lastFrameTime + (ok ? 3.0 : 10.0);
    if (ok) pom2::log().info("Media", tapeStatusMessage);
    else    pom2::log().warn("Media", tapeStatusMessage);
#endif
}
