// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "CommanderState.h"

namespace pom2 {

DiskCommander_ImGui::DiskCommander_ImGui(DiskCommanderHost host)
    : state_(std::make_unique<State>(std::move(host))) {}

DiskCommander_ImGui::~DiskCommander_ImGui() = default;

void DiskCommander_ImGui::open(const std::string& path)
{
    if (!path.empty()) {
        state_->openCatalog(path);
        return;
    }
    const auto& active = state_->panes_[state_->activePane_];
    if (!active.host() && active.catalogPath_.empty()) {
        if (state_->services.listMounted) {
            for (const auto& disk : state_->services.listMounted()) {
                if (!disk.path.empty()) {
                    state_->openCatalog(disk.path);
                    return;
                }
            }
        }
#ifndef __EMSCRIPTEN__
        for (auto& pane : state_->panes_) pane.openHost(".");
#endif
    }
    state_->catalogOpen_ = state_->catalogFocusRequested_ = true;
}

void DiskCommander_ImGui::render() { state_->renderCatalog(); }
bool DiskCommander_ImGui::hasFocus() const { return state_->catalogHasFocus(); }
bool DiskCommander_ImGui::isOpen() const { return state_->catalogOpen_; }

#ifdef __EMSCRIPTEN__
void DiskCommander_ImGui::receiveImport(std::string path, std::string error)
{
    state_->receiveCatalogImport(std::move(path),std::move(error));
}
#endif
} // namespace pom2
