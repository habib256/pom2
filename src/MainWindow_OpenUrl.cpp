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

// File ▸ Open disk from URL: a link to a disk image (or to a .zip / .gz of
// one), fetched by MediaSource into the media cache on a thread of its own —
// the window keeps painting and the download can be cancelled — then booted
// through insertAndBootImage like a dropped file.

#include "MainWindow.h"
#include "Logger.h"
#include "MediaSource.h"

#include "imgui.h"
#include "Utf8Path.h"

#include <filesystem>

void MainWindow::renderOpenUrlPopup()
{
    // The download finished: boot what it gave, on this (the UI) thread.
    std::string source;
    pom2::MediaSourceResult result;
    const bool finished = urlFetch_.take(source, result);
    if (finished) {
        std::string err = result.error;
        if (result.ok && insertAndBootImage(result.localPath, err)) {
            tapeStatusMessage = "Opened from URL: " +
                pom2::utf8(pom2::fsPath(result.localPath).filename());
            pom2::log().info("URL", source + " -> " + result.localPath);
        } else {
            tapeStatusMessage = "URL failed: " + err;
            pom2::log().warn("URL", source + ": " + err);
            showDiskRefusal(source, err);
        }
        tapeStatusUntil = lastFrameTime + 5.0;
    }

    if (openUrlRequested_) {
        openUrlRequested_ = false;
        ImGui::OpenPopup("Open disk from URL");
    }
    ImGui::SetNextWindowSize(ImVec2(560, 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Open disk from URL", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    if (finished) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const bool busy = urlFetch_.busy();
    ImGui::TextWrapped("http:// or https:// link to a disk image, or to a .zip, .7z or .gz holding one "
                       "(Asimov, archive.org…). It is downloaded into the media cache and booted.");
    ImGui::BeginDisabled(busy);
    ImGui::SetNextItemWidth(-1);
    const bool enter = ImGui::InputText("##url", urlInput_, sizeof urlInput_,
                                        ImGuiInputTextFlags_EnterReturnsTrue);
    const std::string url = urlInput_;
    const bool valid = pom2::isHttpUrl(url);
    ImGui::BeginDisabled(!valid);
    const bool open = ImGui::Button("Download and boot") || (enter && valid);
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (open && !busy) urlFetch_.start(url, pom2::mediaCacheDir());
    ImGui::SameLine();
    if (busy) {
        ImGui::TextDisabled("downloading…");
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) urlFetch_.cancel();
    } else if (ImGui::Button("Close")) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
