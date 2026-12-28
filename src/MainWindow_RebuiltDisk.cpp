// SPDX-License-Identifier: GPL-3.0-or-later
// "Restart when a disk is rebuilt" (File menu, --watch-disks): the policy is
// RebuiltDiskWatch.h; this is its clock, its setting and its message.
#include "MainWindow.h"
#include "EmulationController.h"
#include "Logger.h"
#include "MediaSource.h"
#include "Settings.h"
#include "debugger/Debugger_ImGui.h"
#include "imgui.h"

namespace { constexpr char kKey[] = "restart_on_rebuilt_disk"; }

void MainWindow::renderRebuiltDiskMenuItem()
{
#ifndef __EMSCRIPTEN__
    bool on = rebuiltDiskForced_ || settings->getBool(kKey, false);
    if (ImGui::MenuItem("Restart when a disk is rebuilt", nullptr, &on)) {
        settings->setBool(kKey, on);
        rebuiltDiskForced_ = false;
        rebuiltDisks_.reset();   // from the files as they stand now
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("For writing Apple II programs. When your assembler or another tool rewrites\n"
                          "the image of a disk in a drive, POM2 puts the new version in that drive\n"
                          "and restarts on it. With a symbol file loaded, it is read again: the\n"
                          "breakpoints on a label follow it, the others are removed.");
#endif
}

void MainWindow::pollRebuiltDisks()
{
#ifndef __EMSCRIPTEN__
    const bool automatic = rebuiltDiskForced_ || settings->getBool(kKey, false);
    // The toolbar's Restart needs to know what changed since the mount.
    if (!automatic && !settings->getBool("advanced_tools", false)) {
        rebuiltDisks_.reset();
        return;
    }
    if (kiosk_.open()) return;   // the menu holds the machine: after it
    // RebuiltDiskWatch counts its waits in these polls.
    constexpr double kPollSeconds = 0.25;
    if (lastFrameTime < rebuiltDiskNextPoll_) return;
    rebuiltDiskNextPoll_ = lastFrameTime + kPollSeconds;
    const auto rebuilt = rebuiltDisks_.poll(pom2::mountedImageLocations(*controller), automatic);
    if (rebuilt.empty() || !romLoaded_) return;
    restartProgram(rebuilt);
#endif
}

void MainWindow::restartOnNewestDisks()
{
#ifndef __EMSCRIPTEN__
    if (!romLoaded_) return;
    if (restartProgram(rebuiltDisks_.changed(pom2::mountedImageLocations(*controller))))
        rebuiltDisks_.reset();   // else the refused image is tried again next time
#endif
}

bool MainWindow::restartProgram(const std::vector<pom2::MountedImageLocation>& rebuilt)
{
    std::string error, stops;
    const bool ok = pom2::restartOnRebuiltDisks(*controller, *settings, *storageCoordinator_, rebuilt, error,
        [&] { stops = debuggerPanel->followRebuiltProgram(*controller); });
    if (!ok) tapeStatusMessage = "Rebuilt disk not mounted: " + error;
    else if (rebuilt.empty()) tapeStatusMessage = "Restarted";
    else tapeStatusMessage = "Rebuilt: " + pom2::mediaDisplayName(rebuilt.front().image()) + " - restarted";
    if (ok && !stops.empty()) tapeStatusMessage += "; " + stops;
    tapeStatusUntil = lastFrameTime + (!ok ? 10.0 : stops.empty() ? 3.0 : 6.0);
    if (ok) pom2::log().info("Media", tapeStatusMessage);
    else    pom2::log().warn("Media", tapeStatusMessage);
    return ok;
}
