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

// MainWindow_ConfigProfiles — Machine ▸ Open / Save configuration profile:
// the two modal dialogs. What a profile's files are, how one is replaced
// and the built-in ones are ConfigProfileStore's (tested without a
// window, `config_profile_store`); saving the running machine into a stage
// is MainWindow::saveConfigProfile (MainWindow_Session.cpp). Moved out of
// MainWindow_Chrome.cpp on 2026-12-16, when it grew the built-in profile
// and the replace confirmation.

#include "MainWindow.h"

#include "ConfigProfileStore.h"
#include "ResourcePaths.h"

#include "imgui.h"
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>

void MainWindow::renderConfigProfileDialog()
{
#ifndef __EMSCRIPTEN__
    constexpr auto openTitle = "Open configuration profile";
    constexpr auto deleteTitle = "Delete configuration profile";
    if (std::exchange(configProfileOpenRequested_, false)) {
        configProfileEntries_ = pom2::configProfileEntries();
        configProfileName_[0] = '\0';
        // The Welcome panel's "Simple setup for beginners" opens this
        // dialog with the first built-in already chosen.
        if (std::exchange(configProfilePickBasic_, false))
            std::snprintf(configProfileName_, sizeof(configProfileName_), "%s",
                          pom2::builtinConfigs().front().key);
        configProfileError_.clear();
        ImGui::OpenPopup(openTitle);
    }
    if (ImGui::BeginPopupModal(openTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize |
                                                  ImGuiWindowFlags_NoSavedSettings)) {
        const auto active = pom2::userConfigDir();
        ImGui::TextUnformatted("Opening a profile restarts POM2.");
        if (ImGui::BeginListBox("##Profiles", ImVec2(ImGui::GetFontSize() * 30, 0))) {
            const auto select = [&](const char* label, const std::string& key, bool current) {
                ImGui::PushID(key.c_str());
                if (ImGui::Selectable(label, key == configProfileName_,
                                      current ? ImGuiSelectableFlags_Disabled : 0)) {
                    std::snprintf(configProfileName_, sizeof(configProfileName_), "%s", key.c_str());
                    configProfileError_.clear();
                }
                if (current) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(current)");
                }
                ImGui::PopID();
            };
            select("Default configuration", "", !pom2::usingNamedConfig());
            for (const auto& entry : configProfileEntries_)
                select(entry.label.c_str(), entry.key, pom2::configProfileDir(entry.key) == active);
            ImGui::EndListBox();
        }
        const std::string selected = configProfileName_;
        const pom2::BuiltinConfig* builtin = nullptr;
        for (const auto& b : pom2::builtinConfigs())
            if (selected == b.key) builtin = &b;
        if (builtin)
            ImGui::TextDisabled("%s\nYour changes stay in it; restore the original at any time.",
                                builtin->summary);
        ImGui::BeginDisabled(selected.empty() && !pom2::usingNamedConfig());
        if (ImGui::Button("Restart and open")) {
            const auto entries = pom2::configProfileEntries();
            const bool listed = std::any_of(entries.begin(), entries.end(),
                                            [&](const auto& e) { return e.key == selected; });
            if (!selected.empty() && !listed) {
                configProfileEntries_ = entries;
                configProfileName_[0] = '\0';
                configProfileError_ = "That profile is no longer available.";
            } else {
                configProfileRestart_ = selected;
                glfwSetWindowShouldClose(window, GLFW_TRUE);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        // The built-in can be deleted once it has been opened (it then holds
        // the user's changes); deleting it gives the original back.
        ImGui::BeginDisabled(selected.empty() || settingsReadOnly() ||
                             pom2::configProfileDir(selected) == active ||
                             (builtin && !pom2::builtinConfigCreated(*builtin)));
        if (ImGui::Button(builtin ? "Restore original..." : "Delete...")) ImGui::OpenPopup(deleteTitle);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || (!ImGui::IsPopupOpen(deleteTitle) &&
                                       ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
            ImGui::CloseCurrentPopup();
        if (!configProfileError_.empty()) ImGui::TextWrapped("%s", configProfileError_.c_str());
        if (ImGui::BeginPopupModal(deleteTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize |
                                                        ImGuiWindowFlags_NoSavedSettings)) {
            if (builtin) {
                ImGui::Text("Delete your changes to the built-in %s profile?", builtin->name);
                ImGui::TextUnformatted("POM2 moves them to deleted-profiles; the next opening\n"
                                       "starts from the original again.");
            } else {
                ImGui::Text("Delete \"%s\"?", selected.c_str());
                ImGui::TextUnformatted("POM2 moves the profile to deleted-profiles.");
            }
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                ImGui::CloseCurrentPopup();
            ImGui::SetItemDefaultFocus();
            ImGui::SameLine();
            if (ImGui::Button(builtin ? "Delete changes" : "Delete profile")) {
                if (pom2::deleteConfigProfile(selected, configProfileError_)) {
                    configProfileEntries_ = pom2::configProfileEntries();
                    if (!builtin) configProfileName_[0] = '\0';
                    configProfileError_.clear();
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        ImGui::EndPopup();
    }

    constexpr auto title = "Save configuration profile";
    constexpr auto replaceTitle = "Replace configuration profile";
    if (std::exchange(configProfileRequested_, false)) {
        configProfileName_[0] = '\0';
        configProfileError_.clear();
        ImGui::OpenPopup(title);
    }
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize |
                                               ImGuiWindowFlags_NoSavedSettings)) return;
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool submit = ImGui::InputText("Name", configProfileName_, sizeof(configProfileName_),
                                         ImGuiInputTextFlags_EnterReturnsTrue);
    // A name already saved is replaced only once the user agrees to it.
    const auto save = [&](bool replace) {
        bool exists = false;
        configProfileError_.clear();
        if (saveConfigProfile(configProfileName_, replace, configProfileError_, exists)) {
            tapeStatusMessage = std::string(replace ? "Replaced configuration: "
                                                    : "Saved configuration: ") + configProfileName_;
            tapeStatusUntil = lastFrameTime + 5.0;
            return true;
        }
        if (exists) ImGui::OpenPopup(replaceTitle);
        return false;
    };
    if ((ImGui::Button("Save") || submit) && save(false)) ImGui::CloseCurrentPopup();
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || (!ImGui::IsPopupOpen(replaceTitle) &&
                                   ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
        ImGui::CloseCurrentPopup();
    if (!configProfileError_.empty()) ImGui::TextWrapped("%s", configProfileError_.c_str());
    bool saved = false;
    if (ImGui::BeginPopupModal(replaceTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize |
                                                     ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::Text("A profile called \"%s\" already exists. Replace it?", configProfileName_);
        ImGui::TextUnformatted("It then holds this machine, its settings and this layout.\n"
                               "If the save fails, the old profile is kept as it was.");
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            ImGui::CloseCurrentPopup();
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (ImGui::Button("Replace")) {
            saved = save(true);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (saved) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
#endif
}
