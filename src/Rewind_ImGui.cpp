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

// Rewind_ImGui — see Rewind_ImGui.h.

#include "Rewind_ImGui.h"

#include "CpuClock.h"          // VideoTiming / pom2VideoTiming
#include "EmulationController.h"
#include "RewindBuffer.h"
#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace pom2 {
namespace {

/// Cycles per second the machine is *actually* running at, for turning an
/// emuCycles span into the seconds figures on the timeline.
///
/// This used to be a hardcoded 1022727.0. That is the NTSC nominal, and it
/// is wrong on two of POM2's profiles:
///   * **//c Plus** runs its built-in Zip-compatible accelerator at ~4.09
///     MHz. Dividing its cycle stamps by the NTSC clock reported a 30-second
///     ring as "120.0 s", disagreeing by a factor of four with the "history
///     (s)" slider sitting right beside it.
///   * **PAL** runs 20280 cycles at 50.08 Hz (1.015625 MHz).
///
/// The worker's own budget is the honest source: cyclesPerFrame x refresh
/// is what it spends per wall-clock second at 1×, and a socket or slot
/// accelerator (the //c Plus's, a Zip Chip, a TransWarp) multiplies that —
/// which the live clock carries (emulatedCpuClockHz ÷ the stock clock).
/// Since 2026-10-21 the //c Plus's 4× is that accelerator, not its budget.
double effectiveCpuHz(EmulationController& ctrl)
{
    const VideoTiming& t = pom2VideoTiming(ctrl.getVideoStandard());
    double hz = static_cast<double>(ctrl.getCyclesPerFrame()) *
                static_cast<double>(t.refreshHz);
    // The live clock carries the speed setting's budget as well as the
    // accelerator (applyAcceleratorClock), and cyclesPerFrame already holds
    // the former: divide it back out, or 2x reads as 4x.
    const int base = ctrl.getBaseCyclesPerFrame();
    const double baseRatio = base > 0
        ? static_cast<double>(base) / t.cyclesPerFrame : 1.0;
    const double mul = ctrl.emulatedCpuClockHz() /
                       (static_cast<double>(t.cpuClockHz) * baseRatio);
    if (mul > 0.0) hz *= mul;
    return hz > 0.0 ? hz : static_cast<double>(t.cpuClockHz);
}

}  // namespace

void Rewind_ImGui::syncScrub(EmulationController& ctrl)
{
    // The controller owns the scrub; this flag is a view of it. Any resume
    // that did not come through this panel — toolbar Play, Machine > Run, the
    // `machine.run` palette command, the kiosk menu — ended the scrub behind
    // our back. Without this resync `scrubbing_` stayed true forever: the next
    // drag skipped beginScrubIfNeeded's park (early-out below), so it seeked a
    // RUNNING machine and the slider visibly did nothing, and a released F6
    // hold called rewindEndAndResume with a stale cursor, teleporting the
    // machine back into a timeline the user had already left.
    if (scrubbing_ && !ctrl.rewindScrubbing()) scrubbing_ = false;
}

void Rewind_ImGui::beginScrubIfNeeded(EmulationController& ctrl)
{
    // rewindBeginScrub() stops the worker and waits for it to park before it
    // touches the ring. That wait runs on the UI thread and is BOUNDED —
    // EmulationController::waitUntilParked() polls at most 200 x 1 ms.
    // In practice the worker parks within one frame budget
    // (<= ~16 ms at 60 Hz, sooner under turbo), and this runs once per scrub,
    // not once per drag frame (the early-out below).
    syncScrub(ctrl);
    if (scrubbing_) return;
    if (ctrl.rewindBeginScrub()) {
        scrubbing_ = true;
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        cursor_ = ctrl.rewind().empty() ? 0 : ctrl.rewind().size() - 1;
    }
}

void Rewind_ImGui::seekTo(EmulationController& ctrl, long index)
{
    if (!scrubbing_) return;
    if (index < 0) index = 0;
    const size_t got = ctrl.rewindSeek(static_cast<size_t>(index));
    if (got != RewindBuffer::kNoFrame) cursor_ = got;
}

void Rewind_ImGui::holdRewind(EmulationController& ctrl, size_t frames)
{
    beginScrubIfNeeded(ctrl);
    if (scrubbing_) seekTo(ctrl, static_cast<long>(cursor_) - static_cast<long>(frames));
}

void Rewind_ImGui::releaseHold(EmulationController& ctrl)
{
    syncScrub(ctrl);
    if (!scrubbing_) return;
    ctrl.rewindEndAndResume(cursor_);
    scrubbing_ = false;
}

// A group may leave the ring while the running machine parks. Seek by
// the displayed cycle rather than applying a stale index to the new ring.
void Rewind_ImGui::seekSample(EmulationController& ctrl, size_t index)
{
    if (index >= samples_.size()) return;
    beginScrubIfNeeded(ctrl);
    if (!scrubbing_) return;
    const size_t got = ctrl.rewindSeekToCycle(samples_[index].cycle);
    if (got != RewindBuffer::kNoFrame) cursor_ = got;
}

// One point per capture. Keep the same frame axis as the slider, even
// when the CPU speed changed during recording. Never decode a snapshot
// just for hover, or hold the worker lock while issuing draw commands.
//
// `canSeek` is the ring's Record flag: with recording off the frames stay
// (and are drawn) but `rewindBeginScrub` refuses, so the seek controls are
// disabled and say why instead of doing nothing (bug hunt 2026-12-19).
void Rewind_ImGui::drawPcTrace(EmulationController& ctrl, double cpuHz, bool canSeek)
{
    if (samples_.empty()) return;
    const size_t last = samples_.size() - 1;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("PC prefix $");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(5 * ImGui::GetFontSize());
    ImGui::InputText("##pcPrefix", pcPrefix_, sizeof pcPrefix_,
                     ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_CharsUppercase);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("One PC sample per frame. C6 matches $C600-$C6FF. C600 matches $C600.");
    ImGui::SameLine();
    if (ImGui::Button("Clear##pcPrefix")) pcPrefix_[0] = 0;

    const bool filtering = pcPrefix_[0] != 0;
    const unsigned shift = 4u * (4u - unsigned(std::strlen(pcPrefix_)));
    const unsigned prefix = unsigned(std::strtoul(pcPrefix_, nullptr, 16));
    const auto matches = [&](size_t i) {
        return filtering && (unsigned(samples_[i].pc) >> shift) == prefix;
    };
    if (filtering) {
        // Live is just past the final sample so Previous can select it.
        const size_t current = scrubbing_ ? cursor_ : samples_.size();
        size_t prev = samples_.size(), next = samples_.size(), hits = 0;
        for (size_t i = 0; i <= last; ++i) {
            if (!matches(i)) continue;
            ++hits;
            if (i < current) prev = i;
            if (i > current && next > last) next = i;
        }
        const auto jump = [&](const char* label, size_t index) {
            ImGui::SameLine();
            ImGui::BeginDisabled(index > last || !canSeek);
            if (ImGui::Button(label)) seekSample(ctrl, index);
            ImGui::EndDisabled();
        };
        jump("Previous", prev);
        jump("Next", next);
        ImGui::SameLine();
        ImGui::Text("%zu matching frame%s", hits, hits == 1 ? "" : "s");
    }
    const float width = std::max(8.0f, ImGui::GetContentRegionAvail().x);
    const float height = 4 * ImGui::GetFontSize();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##pcTrace", ImVec2(width, height));
    const auto point = [&](size_t i) {
        return ImVec2(origin.x + 2 + (width - 4) * (last ? float(i) / last : 0.5f),
                      origin.y + 2 + (height - 4) * (1 - samples_[i].pc / 65535.0f));
    };
    auto* draw = ImGui::GetWindowDrawList();
    const auto axis = ImGui::GetColorU32(ImGuiCol_Border);
    const auto dot = ImGui::GetColorU32(ImGuiCol_PlotLines, filtering ? 0.32f : 1.0f);
    const auto hit = ImGui::GetColorU32(ImGuiCol_PlotHistogram);
    const auto marker = [&](size_t i, ImU32 color) {
        const auto pos = point(i);
        draw->AddLine({pos.x, origin.y}, {pos.x, origin.y + height}, color);
        draw->AddCircleFilled(pos, 3, color);
    };
    draw->AddRectFilled(origin, {origin.x + width, origin.y + height},
                        ImGui::GetColorU32(ImGuiCol_FrameBg), 3);
    for (int j = 1; j < 4; ++j) {
        const float y = origin.y + height * j / 4;
        draw->AddLine({origin.x, y}, {origin.x + width, y}, axis);
    }
    const auto text = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    draw->AddText({origin.x + 5, origin.y + 2}, text, "$FFFF");
    draw->AddText({origin.x + 5, origin.y + height - ImGui::GetFontSize() - 2},
                  text, "$0000");
    for (size_t i = 0; i <= last; ++i) {
        const auto pos = point(i);
        const bool match = matches(i);
        const float r = match ? 2.0f : 1.0f;
        draw->AddRectFilled({pos.x - r, pos.y - r}, {pos.x + r, pos.y + r}, match ? hit : dot);
    }
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        const float fraction = (ImGui::GetMousePos().x - origin.x - 2) / (width - 4);
        const size_t i = size_t(std::clamp(fraction, 0.0f, 1.0f) * last + 0.5f);
        const auto sample = samples_[i];
        marker(i, ImGui::GetColorU32(ImGuiCol_Text));
        ImGui::SetTooltip("PC $%04X   Cycle %llu\nFrame %zu   %.3f s ago\n%s",
                          unsigned(sample.pc), static_cast<unsigned long long>(sample.cycle),
                          i + 1, (samples_.back().cycle - sample.cycle) / cpuHz,
                          canSeek ? "Drag to rewind" : "Tick Record to rewind");
        // One seek per sample the drag reaches: a restore that fails leaves
        // `cursor_` behind, and comparing against it alone reissued the full
        // reconstruct under the state lock on every held frame.
        if (canSeek && ImGui::IsItemActive() && i != dragAsked_
            && (!scrubbing_ || i != cursor_)) {
            dragAsked_ = i;
            seekSample(ctrl, i);
        }
    }
    if (!ImGui::IsItemActive()) dragAsked_ = RewindBuffer::kNoFrame;
    marker(scrubbing_ ? std::min(cursor_, last) : last,
           ImGui::GetColorU32(ImGuiCol_PlotLinesHovered));
}

Rewind_ImGui::FrameResult Rewind_ImGui::render(const char* title, bool& open,
                                               EmulationController& ctrl,
                                               float /*deltaSeconds*/)
{
    FrameResult res;

    syncScrub(ctrl);

    ImGui::SetNextWindowSize(ImVec2(580, 248), ImGuiCond_FirstUseEver);
    // A window saved before the PC trace existed is 132 high in the ini and
    // FirstUseEver no longer applies to it: keep the transport row reachable.
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(20 * ImGui::GetFontSize(), 14 * ImGui::GetFrameHeightWithSpacing()),
        ImVec2(FLT_MAX, FLT_MAX));
    const bool visible = ImGui::Begin(title, &open);

    // Even when collapsed, notice a cleared ring and end any scrub.
    bool     enabled = false;
    size_t   count = 0, bytes = 0, maxFrames = 0;
    uint64_t oldest = 0, newest = 0;
    {
        std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
        RewindBuffer& rb = ctrl.rewind();
        enabled   = rb.enabled();
        count     = rb.size();
        bytes     = rb.bytes();
        maxFrames = rb.maxFrames();
        oldest    = rb.oldestCycle();
        newest    = rb.newestCycle();
        if (visible) {
            samples_.clear();
            samples_.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                const auto frame = rb.infoAt(i);
                samples_.push_back({frame.cycle, frame.pc});
            }
        }
    }
    // The ring was cleared mid-scrub (a media write, a drop, Assemble and
    // advance, an Apply): end the scrub through the controller, which
    // resumes the live machine — forgetting it here left F6's release with
    // nothing to resume and the controller still scrubbing (bug hunt
    // 2026-12-10).
    if (scrubbing_ && count == 0) {
        ctrl.rewindEndAndResume(cursor_);
        scrubbing_ = false;
    }
    const bool running    = ctrl.getMode() == EmulationController::Mode::Running;
    const bool haveFrames = count > 0;

    if (!visible) { ImGui::End(); return res; }

    // ── Record toggle + buffer stats ─────────────────────────────────────
    bool rec = enabled;
    if (ImGui::Checkbox("Record", &rec)) {
        // setEnabled is no longer just an atomic flip: re-enabling restarts
        // the delta chain (sinceKeyframe_ = 0, prevBlob_.clear() — the
        // timeline-splice fix), and the worker's capture() reads and
        // move-assigns prevBlob_ under stateMtx. Unserialised, the clear
        // races that vector access (UB), or slips after a capture and the
        // first resumed frame deltas against the stale pre-pause blob —
        // the exact splice bug the clear was added to fix. Same lock the
        // history slider below already takes.
        if (rec) {
            std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
            ctrl.rewind().setEnabled(true);
            res.statusMessage = "Rewind: recording on";
        } else {
            if (scrubbing_) { ctrl.rewindEndAndResume(cursor_); scrubbing_ = false; }
            std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
            ctrl.rewind().setEnabled(false);
            res.statusMessage = "Rewind: recording off";
        }
    }
    ImGui::SameLine();
    const double cpuHz   = effectiveCpuHz(ctrl);
    const double spanSec = newest >= oldest ? (newest - oldest) / cpuHz : 0.0;
    ImGui::Text("%zu frames  ·  %.1f s  ·  %.1f MB",
                count, spanSec, static_cast<double>(bytes) / (1024.0 * 1024.0));
    ImGui::SameLine();
    // History length in seconds. The ring counts *frames*, so the
    // conversion is the profile's refresh rate, not a hardcoded 60 — on the
    // 50 Hz PAL profiles that constant made the slider read 20 % short.
    // Takes effect immediately; shrinking evicts the oldest frames. Disabled
    // while scrubbing because front-eviction would shift every frame index
    // and desync `cursor_`.
    const int  refreshHz = pom2VideoTiming(ctrl.getVideoStandard()).refreshHz;
    int histSec = static_cast<int>(maxFrames /
                                   static_cast<size_t>(refreshHz));
    if (histSec < 1) histSec = 1;
    ImGui::SetNextItemWidth(150.0f);
    ImGui::BeginDisabled(scrubbing_);
    if (ImGui::SliderInt("history (s)", &histSec, 5, 120)) {
        {
            std::lock_guard<pom2::StateMutex> lk(ctrl.stateMutex());
            ctrl.rewind().setMaxFrames(static_cast<size_t>(histSec) *
                                       static_cast<size_t>(refreshHz));
        }
        // Report it up so the host can persist it — see FrameResult.
        res.historySecondsChanged = histSec;
    }
    ImGui::EndDisabled();
    if (!enabled && !haveFrames)
        ImGui::TextDisabled("Enable Record, run for a moment, then scrub the timeline below.");

    // ── Timeline ──────────────────────────────────────────────────────────
    drawPcTrace(ctrl, cpuHz, enabled);
    const int maxIdx = haveFrames ? static_cast<int>(count - 1) : 0;
    int sliderVal = scrubbing_ ? static_cast<int>(cursor_) : maxIdx;
    ImGui::BeginDisabled(!haveFrames);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::SliderInt("##timeline", &sliderVal, 0, maxIdx, "")) {
        seekSample(ctrl, static_cast<size_t>(sliderVal));
    }
    ImGui::EndDisabled();

    if (haveFrames) {
        const size_t index = scrubbing_ ? std::min(cursor_, count - 1) : count - 1;
        const auto sample = samples_[index];
        ImGui::Text("%s   PC $%04X   Cycle %llu   %.3f s ago   (%zu / %zu)",
                    scrubbing_ ? "Scrubbing" : "Latest", unsigned(sample.pc),
                    static_cast<unsigned long long>(sample.cycle),
                    (newest - sample.cycle) / cpuHz, index + 1, count);
    } else {
        ImGui::TextDisabled("No frames recorded");
    }

    // ── Transport ─────────────────────────────────────────────────────────
    ImGui::BeginDisabled(!haveFrames);
    if (ImGui::Button("|<"))  { beginScrubIfNeeded(ctrl); seekTo(ctrl, 0); }
    ImGui::SameLine();
    ImGui::Button("<< hold");                          // press-and-hold = live rewind
    if (ImGui::IsItemActive() && haveFrames) {
        beginScrubIfNeeded(ctrl);
        seekTo(ctrl, static_cast<long>(cursor_) - rewindSpeed_);
    }
    ImGui::SameLine();
    if (ImGui::Button("<|"))  { beginScrubIfNeeded(ctrl); seekTo(ctrl, static_cast<long>(cursor_) - 1); }
    ImGui::SameLine();
    if (ImGui::Button("|>"))  { beginScrubIfNeeded(ctrl); seekTo(ctrl, static_cast<long>(cursor_) + 1); }
    ImGui::SameLine();
    if (ImGui::Button("resume here")) {
        if (scrubbing_) { ctrl.rewindEndAndResume(cursor_); scrubbing_ = false; }
        else ctrl.setMode(EmulationController::Mode::Running);
        res.statusMessage = "Rewind: resumed live";
    }
    ImGui::EndDisabled();

    ImGui::SameLine();
    if (running) {
        if (ImGui::Button("Pause")) ctrl.setMode(EmulationController::Mode::Stopped);
    } else {
        if (ImGui::Button("Play ")) {
            if (scrubbing_) { ctrl.rewindEndAndResume(cursor_); scrubbing_ = false; }
            else ctrl.setMode(EmulationController::Mode::Running);
        }
    }

    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    const char* speeds[] = { "1x", "2x", "4x" };
    int speedIdx = (rewindSpeed_ >= 4) ? 2 : (rewindSpeed_ >= 2 ? 1 : 0);
    if (ImGui::Combo("##rwspeed", &speedIdx, speeds, 3))
        rewindSpeed_ = (speedIdx == 2) ? 4 : (speedIdx == 1 ? 2 : 1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hold-rewind speed");

    ImGui::End();
    return res;
}

}  // namespace pom2
