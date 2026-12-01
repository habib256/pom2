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

#include "AyTracePanel.h"
#include "EmulationController.h"
#include "Memory.h"
#include "Mockingboard.h"
#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <utility>

namespace {
using pom2::aymusic::EnvelopeEdge;
auto levelAt(const std::vector<EnvelopeEdge>& edges, int cycle)
{
    auto after = std::upper_bound(edges.begin(), edges.end(), cycle,
        [](int c, const EnvelopeEdge& e) { return static_cast<unsigned>(c) < e.cycle; });
    return after == edges.begin() ? after : std::prev(after);
}

void drawTrace(const pom2::aymusic::TraceReplay& replay, uint64_t origin, int left, int right, int& cursor)
{
    const ImVec2 originPos = ImGui::GetCursorScreenPos();
    const float labelWidth = ImGui::CalcTextSize("8913  ").x;
    const ImVec2 pos(originPos.x + labelWidth, originPos.y);
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x - labelWidth);
    const float row = ImGui::GetTextLineHeight() * 3.f, height = row * 3;
    ImGui::InvisibleButton("##trace", {width + labelWidth, height});
    if (ImGui::IsItemClicked()) {
        const float fraction = std::clamp((ImGui::GetIO().MousePos.x - pos.x) / width, 0.f, 1.f);
        cursor = std::min(right - 1, left + static_cast<int>(fraction * (right - left)));
    }
    auto* draw = ImGui::GetWindowDrawList();
    const auto xAt = [&](int c) { return pos.x + width * (c - left) / (right - left); };
    draw->AddRectFilled(pos, {pos.x + width, pos.y + height}, ImGui::GetColorU32(ImGuiCol_FrameBg));
    const ImU32 colors[] = {IM_COL32(92,209,255,255), IM_COL32(255,184,80,255)};
    for (int lane = 0; lane < 3; ++lane)
        draw->AddText({originPos.x, pos.y + 2 * row + lane * row / 3}, ImGui::GetColorU32(ImGuiCol_TextDisabled),
                      lane == 0 ? "R11" : lane == 1 ? "R12" : "R13");
    for (int model = 0; model < 2; ++model) {
        draw->AddText({originPos.x, pos.y + model * row}, colors[model], model ? "8913" : "8910");
        const auto& edges = replay.voices[model].envelope;
        if (edges.empty()) continue;
        auto edge = levelAt(edges, left);
        const float bottom = pos.y + (model + 1) * row - 2;
        float oldY = bottom - (row - 5) * edge->level / 15.f;
        float oldX = pos.x;
        // Aggregate subpixel transitions while retaining their extremes.
        for (int px = 0; px < static_cast<int>(width); ++px) {
            const int until = left + static_cast<int>((px + 1.0) * (right - left) / width);
            float hi = oldY, lo = oldY, y = oldY;
            while (edge + 1 != edges.end() && (edge + 1)->cycle <= static_cast<unsigned>(until)) {
                ++edge;
                y = bottom - (row - 5) * edge->level / 15.f;
                hi = std::min(hi, y); lo = std::max(lo, y);
            }
            const float x = pos.x + px + 1;
            draw->AddLine({oldX, oldY}, {x, oldY}, colors[model]);
            if (hi < lo) draw->AddLine({x, hi}, {x, lo}, colors[model]);
            oldY = y; oldX = x;
        }
    }
    for (const auto& w : replay.envelopeWrites) {
        const int c = static_cast<int>(w.cycle - origin);
        if (c < left || c >= right) continue;
        const bool reset = w.reg == pom2::aymusic::kResetReg;
        const int lane = reset ? 0 : w.reg - 11;
        const float y = pos.y + 2 * row + lane * row / 3;
        draw->AddLine({xAt(c), y}, {xAt(c), y + (reset ? row : row / 3) - 1},
                      ImGui::GetColorU32(ImGuiCol_TextDisabled));
    }
    draw->AddLine({xAt(cursor), pos.y}, {xAt(cursor), pos.y + height}, ImGui::GetColorU32(ImGuiCol_Text));
}
}

void pom2::AyTracePanel::render(EmulationController& controller, int slot)
{
    auto& audio = controller.audio();
    bool rebuild = false;
    if (!tracePendingSlot_) {
        if (ImGui::Button("Capture 3 s")) {
            auto state = controller.lockState();
            if (auto* card = dynamic_cast<MockingboardCard*>(state.memory().slotBus().peripheral(slot))) {
                card->startInspectorTrace();
                tracePendingSlot_ = slot;
                traceStatus_.clear();
            }
        }
        if (!traceSourceSlot_) ImGui::TextWrapped("Start capture during playback. Both models replay the same AY writes.");
    } else {
        const bool freeze = ImGui::Button("Freeze now");
        ImGui::SameLine(); ImGui::Text("Capturing slot %d", tracePendingSlot_);
        pom2::aymusic::Capture capture;
        bool ready;
        {
            auto state = controller.lockState();
            auto* card = dynamic_cast<MockingboardCard*>(state.memory().slotBus().peripheral(tracePendingSlot_));
            ready = !card || card->takeInspectorTrace(freeze, capture);
        }
        if (ready) {
            if (capture.endCycle > capture.startCycle) {
                inspectorTrace_ = std::move(capture);
                traceSourceSlot_ = tracePendingSlot_;
                traceCursor_ = traceZoom_ = 0;
                rebuild = true;
            } else traceStatus_ = "Empty capture. Run the machine and capture again.";
            tracePendingSlot_ = 0;
        }
    }
    if (!traceStatus_.empty()) ImGui::TextWrapped("%s", traceStatus_.c_str());
    if (!traceSourceSlot_) return;
    const auto& trace = inspectorTrace_;
    const int duration = static_cast<int>(trace.endCycle - trace.startCycle);
    ImGui::Text("Frozen: slot %d  /  %.3f s  /  %zu writes", traceSourceSlot_, duration / trace.busHz, trace.writes.size());
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Both models start with the captured registers and freshly reset generators.");
    ImGui::SetNextItemWidth(100);
    rebuild |= ImGui::Combo("Socket", &traceChip_, "AY 0\0AY 1\0");
    rebuild |= ImGui::Checkbox("20 Hz output filter", &traceFiltered_);
    const auto rate = audio.getActualSampleRate();
    if (rebuild || rate != inspectorReplay_.rate) {
        audio.playInspectorAudio({}, rate);
        inspectorReplay_ = pom2::aymusic::replayTrace(trace, traceChip_, rate, traceFiltered_);
    }
    const auto& replay = inspectorReplay_;
    if (!replay.rate || replay.voices[0].audio.empty()) { ImGui::TextDisabled("Capture shorter than one sample."); return; }
    ImGui::SetNextItemWidth(100);
    ImGui::Combo("Time span", &traceZoom_, "Full trace\0" "250 ms\0" "25 ms\0" "2.5 ms\0");
    const double seconds[] = {3, .25, .025, .0025};
    const int span = std::clamp(static_cast<int>(seconds[traceZoom_] * trace.busHz), 1, duration);
    const int left = std::clamp(traceCursor_ - span / 2, 0, duration - span);
    ImGui::TextDisabled("Envelope level (0-15) and register writes");
    drawTrace(replay, trace.startCycle, left, left + span, traceCursor_);
    ImGui::SliderInt("Cycle", &traceCursor_, 0, duration - 1);
    ImGui::Text("Bus cycle %llu   +%.3f ms", static_cast<unsigned long long>(trace.startCycle + traceCursor_),
                traceCursor_ * 1000.0 / trace.busHz);
    for (int i = 0; i < 2; ++i) {
        const auto& voice = replay.voices[i];
        const auto edge = levelAt(voice.envelope, traceCursor_);
        const int end = edge + 1 == voice.envelope.end() ? duration : static_cast<int>((edge + 1)->cycle);
        const bool atBoundary = edge == voice.envelope.begin() || edge + 1 == voice.envelope.end();
        ImGui::Text("%s: level %u, plateau %s%.3f ms", i ? "8913" : "8910", edge->level,
                    atBoundary ? ">= " : "", (end - edge->cycle) * 1000.0 / trace.busHz);
    }
    ImGui::BeginDisabled(!audio.isAvailable());
    for (int i = 0; i < 2; ++i) {
        if (i) ImGui::SameLine();
        if (ImGui::Button(i ? "Play 8913" : "Play 8910")) {
            const auto& pcm = replay.voices[i].audio;
            const auto start = static_cast<std::size_t>(traceCursor_ * double(rate) / trace.busHz);
            audio.playInspectorAudio(std::vector<float>(pcm.begin() + std::min(start, pcm.size()), pcm.end()), rate);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Stop")) audio.playInspectorAudio({}, rate);
    ImGui::EndDisabled();
    ImGui::TextDisabled("Relative cycle     Register write");
    if (ImGui::BeginChild("##writes", {0, 0})) {
        ImGuiListClipper clip;
        clip.Begin(static_cast<int>(replay.envelopeWrites.size()));
        while (clip.Step()) for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
            const auto& w = replay.envelopeWrites[i];
            const int c = static_cast<int>(w.cycle - trace.startCycle);
            char label[64];
            if (w.reg == 255) std::snprintf(label, sizeof label, "%9d     /RESET", c);
            else std::snprintf(label, sizeof label, "%9d     R%u = $%02X", c, w.reg, w.val);
            ImGui::PushID(i);
            if (ImGui::Selectable(label, c == traceCursor_)) traceCursor_ = c;
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}
