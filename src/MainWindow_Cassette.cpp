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
#include "CassetteDevice.h"
#include "EmulationController.h"
#include "FilePathPicker.h"
#include "Utf8Path.h"
#include "cassettedeck/Pom2CassetteDeck.h"
#include "imgui.h"

#include <filesystem>
#include <system_error>
#include <utility>

// ─── Cassette deck ───────────────────────────────────────────────────────

void MainWindow::renderCassetteDeckWindow(float deltaSeconds)
{
    if (!show(pom2::PanelId::Cassette)) return;

    const auto snap = pom2::captureCassetteDeck(*controller);
    ImGui::SetNextWindowSize(ImVec2(440, 720), ImGuiCond_FirstUseEver);
    auto result = cassetteDeck->render("Cassette Deck",
                                      show(pom2::PanelId::Cassette),
                                      snap,
                                      deltaSeconds);
    pom2::applyCassetteCommands(*controller, result.commands);

    if (!result.statusMessage.empty()) {
        tapeStatusMessage = std::move(result.statusMessage);
        tapeStatusUntil   = lastFrameTime + 4.0;  // show for 4 seconds
    }
}

void MainWindow::renderTapeFileDialogs()
{
    auto pathInput = [](const char* label) {
        ImGui::TextUnformatted(label);
    };

    if (cassetteDeck->loadDialogOpen) {
        ImGui::OpenPopup("Load Tape");
        cassetteDeck->loadDialogOpen = false;
    }
    if (ImGui::BeginPopupModal("Load Tape", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        pathInput("Tape file path (.aci / .wav / .mp3 / .ogg / .flac)");
        pom2::filePathInput("##LoadPath", cassetteDeck->dialogPath);

        pom2::browseFilePath(false, "Load tape", "aci,wav,mp3,ogg,flac", cassetteDeck->dialogPath);

        // Quick list of cassettes/ directory contents (one click → fill).
        // Through the shared cached listing: a modal re-renders every frame,
        // and this rescanned the folder each time with the THROWING
        // filesystem overloads — a directory that goes away mid-walk threw
        // out of the middle of an ImGui frame. See MediaDirectoryCache.
        {
            const auto& listing = mediaDirs_.listing(lastFrameTime,
                "cassettes",
                { "cassettes", "../cassettes", "../../cassettes" },
                { ".aci", ".wav", ".mp3", ".ogg", ".flac" },
                /*recursive=*/false);
            if (!listing.dir.empty()) {
                ImGui::Separator();
                ImGui::TextDisabled("%s/", listing.dir.c_str());
                for (const auto& row : listing.entries) {
                    if (ImGui::Selectable(row.name.c_str()))
                        cassetteDeck->dialogPath = row.path;
                }
            }
        }

        ImGui::Separator();
        if (ImGui::Button("Load", ImVec2(120, 0))) {
            if (controller->loadTape(cassetteDeck->dialogPath)) {
                tapeStatusMessage = "Tape loaded: " + cassetteDeck->dialogPath;
            } else {
                tapeStatusMessage = "Load failed: " + controller->cassette().getLastError();
            }
            tapeStatusUntil = lastFrameTime + 5.0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    if (cassetteDeck->saveDialogOpen) {
        ImGui::OpenPopup("Save Tape");
        cassetteDeck->saveDialogOpen = false;
    }
    if (ImGui::BeginPopupModal("Save Tape", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        pathInput("Output file path (.aci or .wav)");
        std::string& savePath = cassetteDeck->saveDialogPath;
        pom2::filePathInput("##SavePath", savePath);

        pom2::browseFilePath(true, "Save tape", "aci,wav", savePath);

        ImGui::Separator();
        if (ImGui::Button("Save", ImVec2(120, 0))) {
            // saveTape writes WAV for .wav and ACI under ANY other name: give
            // the name its suffix, and replace no file but this deck's own
            // last save.
            const auto ext = pom2::utf8(pom2::fsPath(savePath).extension());
            if (ext != ".aci" && ext != ".ACI" && ext != ".wav" && ext != ".WAV") savePath += ".aci";
            std::error_code ec;
            if (savePath != cassetteDeck->lastSavedPath &&
                std::filesystem::exists(pom2::fsPath(savePath), ec)) {
                tapeStatusMessage = "Save refused: " + savePath + " exists. Choose another name.";
            } else if (controller->saveTape(savePath)) {
                tapeStatusMessage = "Tape saved: " + savePath;
                cassetteDeck->lastSavedPath = savePath;
            } else {
                tapeStatusMessage = "Save failed: " + controller->cassette().getLastError();
            }
            tapeStatusUntil = lastFrameTime + 5.0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // The transient tapeStatusMessage (disk load / boot / eject / screenshot
    // / paste …) is now surfaced in the bottom status bar (renderStatusBar),
    // right-aligned and auto-expiring via tapeStatusUntil — no separate
    // floating overlay.
}
