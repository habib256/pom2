// Pom1 Apple 1 Emulator
// Copyright (C) 2000-2026 Verhille Arnaud

#include "sfxbeep/SfxEditor.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>

#include "imgui.h"
#include "sfxbeep/SfxAsmExport.h"
#include "AtomicFileReplace.h"
#include "sfxbeep/SfxBank.h"
#include "Utf8Path.h"

namespace sfxbeep {

SfxEditor::SfxEditor(ISfxHost* host) : host_(host) {
    std::strncpy(nameBuf_, "sfx", sizeof(nameBuf_) - 1);
    nameBuf_[sizeof(nameBuf_) - 1] = '\0';
    bank_ = parseSfxAsm(kSfxBank);   // the built-in catalogue
    if (!bank_.empty()) loadFromBank(0);
    else markClean();
}

void SfxEditor::markClean() {
    cleanName_ = model_.name();
    cleanSteps_ = model_.steps();
}

void SfxEditor::chooseBankCue(int index) {
    if (index < 0 || index >= static_cast<int>(bank_.size())) return;
    if (modified()) pendingCue_ = index;     // renderReplacePrompt asks
    else takeBankCue(index);
}

void SfxEditor::takeBankCue(int index) {
    loadFromBank(index);
    if (host_) host_->previewSfx(model_.steps());   // audition on click
}

// There is no undo here and the editor holds one sound: a click in the bank
// used to replace unsaved work without a word.
void SfxEditor::renderReplacePrompt() {
    static const char* const kTitle = "Replace your sound?##sfxbeep";
    if (pendingCue_ < 0) return;
    if (!ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::Text("\"%s\" has changes that were not exported.", model_.name().c_str());
    ImGui::Text("Loading \"%s\" from the bank replaces them.",
                bank_[static_cast<std::size_t>(pendingCue_)].name.c_str());
    if (ImGui::Button("Replace")) {
        takeBankCue(pendingCue_);
        pendingCue_ = -1;
    }
    ImGui::SameLine();
    if (ImGui::Button("Keep my changes") || ImGui::IsKeyPressed(ImGuiKey_Escape)) pendingCue_ = -1;
    if (pendingCue_ < 0) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// Copy one built-in bank cue into the working model.
void SfxEditor::loadFromBank(int index) {
    if (index < 0 || index >= static_cast<int>(bank_.size())) return;
    const ParsedSfx& b = bank_[index];
    model_.clear();
    model_.setName(b.name);
    for (const Step& s : b.steps) model_.addStep(s);
    bankSel_ = index;
    selected_ = model_.empty() ? -1 : 0;
    std::strncpy(nameBuf_, b.name.c_str(), sizeof(nameBuf_) - 1);
    nameBuf_[sizeof(nameBuf_) - 1] = '\0';
    markClean();
}

void SfxEditor::render() {
    renderToolbar();
    ImGui::Separator();
    ImGui::Columns(2, "sfxcols", false);
    ImGui::SetColumnWidth(0, 150.0f);
    renderBank();                 // left: the browser
    ImGui::NextColumn();
    renderCurve();                // right: editable curve + step editor
    ImGui::Separator();
    renderStepEditor();
    ImGui::Columns(1);
    if (!status_.empty()) {
        ImGui::Separator();
        ImGui::TextUnformatted(status_.c_str());
    }
    renderExportPrompt();
    renderReplacePrompt();
}

void SfxEditor::renderToolbar() {
    if (ImGui::Button("Play") && host_) host_->previewSfx(model_.steps());
    ImGui::SameLine();
    if (ImGui::Button("Stop") && host_) host_->stopPreview();
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    if (ImGui::Button("Export ASM...")) doExport();

    ImGui::SetNextItemWidth(160.0f);
    if (ImGui::InputText("Name", nameBuf_, sizeof(nameBuf_)))
        model_.setName(nameBuf_);
    ImGui::SameLine();
    ImGui::TextDisabled("%zu steps, %u half-cycles", model_.size(),
                        model_.totalHalfCycles());
}

// Left panel: the built-in bank. Click a name to load it; it also
// auditions immediately so browsing the bank is audible.
void SfxEditor::renderBank() {
    ImGui::TextDisabled("Bank (%zu)", bank_.size());
    // Fill the column down to the foot of the window, keeping room for the
    // status line render() draws under the columns (separator + one line).
    const ImGuiStyle& st = ImGui::GetStyle();
    const float statusH = status_.empty()
        ? 0.0f
        : ImGui::GetTextLineHeightWithSpacing() + st.ItemSpacing.y + 1.0f;
    const float listH = std::max(ImGui::GetContentRegionAvail().y - statusH,
                                 ImGui::GetTextLineHeightWithSpacing() * 6.0f);
    if (ImGui::BeginListBox("##bank", ImVec2(-1.0f, listH))) {
        for (int i = 0; i < static_cast<int>(bank_.size()); ++i) {
            const bool sel = (i == bankSel_);
            if (ImGui::Selectable(bank_[i].name.c_str(), sel)) {
                chooseBankCue(i);
            }
        }
        ImGui::EndListBox();
    }
}

// Bars: one per step. Height encodes PITCH (a rest = flat baseline), width
// encodes duration. Click selects; vertical drag on a bar changes its pitch.
void SfxEditor::renderCurve() {
    const float h = 120.0f;
    ImVec2 origin = ImGui::GetCursorScreenPos();
    float avail = std::max(120.0f, ImGui::GetContentRegionAvail().x);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // background
    dl->AddRectFilled(origin, ImVec2(origin.x + avail, origin.y + h),
                      IM_COL32(20, 20, 26, 255));

    const std::size_t n = model_.size();
    if (n == 0) {
        ImGui::Dummy(ImVec2(avail, h));
        ImGui::TextDisabled("(empty — add a step below)");
        return;
    }

    // Lay bars out proportional to their length (duration).
    unsigned total = std::max(1u, model_.totalHalfCycles());
    float x = origin.x;
    for (std::size_t i = 0; i < n; ++i) {
        const Step& s = model_.at(i);
        float w = avail * (static_cast<float>(s.length) / static_cast<float>(total));
        w = std::max(6.0f, w);
        // pitch → bar height: lower period = higher pitch = taller. period 0 = rest.
        float pitch01 = (s.period == 0) ? 0.0f : (1.0f - s.period / 255.0f);
        float barH = 4.0f + pitch01 * (h - 8.0f);
        ImVec2 p0(x, origin.y + h - barH);
        ImVec2 p1(x + w - 1.0f, origin.y + h);

        ImU32 col = (static_cast<int>(i) == selected_) ? IM_COL32(120, 200, 255, 255)
                    : (s.period == 0)                  ? IM_COL32(70, 70, 80, 255)
                                                       : IM_COL32(90, 160, 90, 255);
        dl->AddRectFilled(p0, p1, col);

        ImGui::SetCursorScreenPos(p0);
        ImGui::PushID(static_cast<int>(i));
        ImGui::InvisibleButton("bar", ImVec2(w - 1.0f, barH < 8.0f ? 8.0f : barH));
        if (ImGui::IsItemActivated()) selected_ = static_cast<int>(i);
        if (ImGui::IsItemActive() && s.period != 0) {
            float dy = ImGui::GetIO().MouseDelta.y;
            if (dy != 0.0f) {
                // drag up = higher pitch = smaller period
                int np = std::clamp(static_cast<int>(s.period) + static_cast<int>(dy), 1, 255);
                Step ns = s; ns.period = static_cast<uint8_t>(np);
                model_.setStep(i, ns);
            }
        }
        ImGui::PopID();
        x += w;
    }
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + h + 2.0f));
    ImGui::Dummy(ImVec2(avail, 1.0f));
}

void SfxEditor::renderStepEditor() {
    if (ImGui::Button("+ Add step")) {
        Step s = (selected_ >= 0) ? model_.at(static_cast<std::size_t>(selected_))
                                  : Step{0x40, 0x10};
        model_.insertStep(selected_ < 0 ? model_.size()
                                        : static_cast<std::size_t>(selected_) + 1, s);
        if (selected_ < 0) selected_ = static_cast<int>(model_.size()) - 1;
        else ++selected_;
    }
    ImGui::SameLine();
    if (ImGui::Button("Delete") && selected_ >= 0 &&
        selected_ < static_cast<int>(model_.size())) {
        model_.removeStep(static_cast<std::size_t>(selected_));
        selected_ = std::min(selected_, static_cast<int>(model_.size()) - 1);
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear")) { model_.clear(); selected_ = -1; }

    if (selected_ < 0 || selected_ >= static_cast<int>(model_.size())) {
        ImGui::TextDisabled("Select a bar to edit its pitch / duration.");
        return;
    }
    Step s = model_.at(static_cast<std::size_t>(selected_));
    int period = s.period, length = s.length;
    bool changed = false;
    ImGui::Text("Step %d", selected_);
    changed |= ImGui::SliderInt("Pitch (period, 0 = rest)", &period, 0, 255, "%d", ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::SliderInt("Duration (half-cycles)", &length, 1, 255, "%d", ImGuiSliderFlags_AlwaysClamp);
    if (changed) {
        s.period = static_cast<uint8_t>(std::clamp(period, 0, 255));
        s.length = static_cast<uint8_t>(std::clamp(length, 1, 255));
        model_.setStep(static_cast<std::size_t>(selected_), s);
    }
}

void SfxEditor::doExport() {
    if (!host_) return;
    std::string path;
    if (host_->pickFilePath(/*forSave=*/true, "Export beeper SFX (.inc)",
                            "ca65 include", "inc,asm", "", std::string(nameBuf_) + ".inc",
                            path)) {
        writeExport(path);
        return;
    }
    if (host_->nativeFilePickerAvailable()) {
        status_ = "Export cancelled.";
        return;
    }
    // No desktop picker (WASM, a Linux box with none): ask for the path here.
    std::snprintf(exportPath_, sizeof(exportPath_), "%s.inc", nameBuf_);
    exportPromptOpen_ = true;
}

void SfxEditor::writeExport(const std::string& path) {
    const std::string text = formatSfxAsm(model_);
    std::error_code ec;   // whole or not at all: the file there may be a good one
    if (pom2::writeFileAtomic(pom2::fsPath(path), text.data(), text.size(), ec)) {
        status_ = "Exported " + path;
        markClean();
    } else {
        status_ = "Could not write " + path + ": " + ec.message();
    }
}

void SfxEditor::renderExportPrompt() {
    if (exportPromptOpen_) {
        ImGui::OpenPopup("Export beeper SFX##sfxbeep");
        exportPromptOpen_ = false;
    }
    if (!ImGui::BeginPopupModal("Export beeper SFX##sfxbeep", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    ImGui::TextUnformatted("File to write (a relative path starts in the current folder):");
    ImGui::SetNextItemWidth(420.0f);
    const bool enter = ImGui::InputText("##exportPath", exportPath_, sizeof(exportPath_),
                                        ImGuiInputTextFlags_EnterReturnsTrue);
    std::error_code ec;
    const bool exists = exportPath_[0] && std::filesystem::exists(pom2::fsPath(exportPath_), ec);
    if (exists) ImGui::TextUnformatted("This file exists and will be replaced.");
    if ((ImGui::Button(exists ? "Replace" : "Export") || (enter && !exists)) && exportPath_[0]) {
        writeExport(exportPath_);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) {
        status_ = "Export cancelled.";
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

}  // namespace sfxbeep
