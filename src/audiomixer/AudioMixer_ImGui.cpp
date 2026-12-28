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

#include "AudioMixer_ImGui.h"
#include "AudioSource.h"
#include "FilePathPicker.h"
#include "imgui.h"
#include <algorithm>
#include <cstdio>

namespace pom2::audiomixer {
namespace {
float labelWidth() { return 8.0f * ImGui::GetFontSize(); }

void meter(float peak, float width)
{
    const float clamped = std::min(1.0f, std::max(0.0f, peak));
    ImVec4 col(0.20f, 0.80f, 0.20f, 1.0f);
    if      (clamped >= 0.95f) col = ImVec4(0.90f, 0.20f, 0.20f, 1.0f);
    else if (clamped >= 0.70f) col = ImVec4(0.90f, 0.75f, 0.20f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, col);
    ImGui::ProgressBar(clamped, ImVec2(width, 0.0f), "");
    ImGui::PopStyleColor();
}
} // namespace

void drawChannel(const char* label, const char* idSuffix, Channel& channel, bool dim)
{
    const float labelColW = labelWidth();
    const ImGuiStyle& st = ImGui::GetStyle();
    const float em     = ImGui::GetFontSize();
    const float avail  = ImGui::GetContentRegionAvail().x;
    // A label longer than the column (the "(samples missing)" rows)
    // pushes its own row right instead of being overdrawn by the slider.
    const float labelW = std::max(labelColW,
                                  ImGui::CalcTextSize(label).x + st.ItemSpacing.x);
    const float meterW = 3.0f * em;
    const float muteW  = ImGui::GetFrameHeight() + st.ItemInnerSpacing.x
                       + ImGui::CalcTextSize("Mute").x;
    const float fixedW = labelW + meterW + muteW
                       + (channel.pan ? 4.0f : 3.0f) * st.ItemSpacing.x;
    // Floor at a still-draggable width: below that the user has shrunk
    // the panel past what the controls need and clipping is on them.
    const float freeW  = std::max(6.0f * em, avail - fixedW);
    const float panW   = channel.pan ? std::min(6.5f * em, freeW * 0.40f) : 0.0f;
    const float volW   = freeW - panW;

    if (dim) ImGui::BeginDisabled();
    ImGui::PushID(idSuffix);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(labelW);
    ImGui::SetNextItemWidth(volW);
    const std::string slid = std::string("##v") + idSuffix;
    ImGui::SliderFloat(slid.c_str(), &channel.volume, 0.0f, 2.0f, "%.2f");
    ImGui::SameLine();
    meter(channel.peak, meterW);
    ImGui::SameLine();
    const std::string muteId = std::string("Mute##") + idSuffix;
    ImGui::Checkbox(muteId.c_str(), &channel.muted);

    if (channel.pan) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(panW);
        float& pan = *channel.pan;
        const std::string panId = std::string("##p") + idSuffix;
        // Build the whole readout ourselves: ImGui takes this string
        // as a printf FORMAT applied to the value, and one with no
        // conversion specifier is printed literally — which is how
        // the "centre" case works, and it saves showing a signed
        // number the user would have to decode. Keep it free of any
        // '%' for that reason: a literal one would have to be
        // doubled or snprintf reads past the end of the format.
        char fmt[24];
        if (pan < -0.005f)
            std::snprintf(fmt, sizeof fmt, "L %.2f", -pan);
        else if (pan > 0.005f)
            std::snprintf(fmt, sizeof fmt, "R %.2f",  pan);
        else
            std::snprintf(fmt, sizeof fmt, "centre");
        ImGui::SliderFloat(panId.c_str(), &pan, -1.0f, 1.0f, fmt, ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) pan = 0.0f;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Stereo placement — right-click to centre");
    }

    // Keep diagnostics from pushing the pan slider off the right edge.
    const float clicks = channel.clicks;
    if (clicks > 0.5f) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + labelW);
        const ImVec4 c = clicks > 20.0f ? ImVec4(0.90f, 0.20f, 0.20f, 1.0f)
                                        : ImVec4(0.90f, 0.75f, 0.20f, 1.0f);
        ImGui::TextColored(c, "%.0f clicks/s", static_cast<double>(clicks));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Frame-to-frame jumps above %.2f full-scale in this\n"
                              "source's own output, per second. A crackle you hear\n"
                              "comes from the row that shows a number here.",
                              static_cast<double>(AudioSource::kClickThreshold));
    }
    ImGui::PopID();
    if (dim) ImGui::EndDisabled();
}

void drawStereo(float left, float right, bool& mono)
{
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("L / R");
    ImGui::SameLine(labelWidth());
    const float width = 5.6f * ImGui::GetFontSize();
    meter(left, width);
    ImGui::SameLine();
    meter(right, width);
    ImGui::SameLine();
    ImGui::Checkbox("Mono", &mono);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Fold the stereo bus down to a centred image.\n"
            "The Mockingboard pans AY1 left and AY2 right on real\n"
            "hardware, so a single-chip tune plays from one speaker;\n"
            "tick this for mono gear or a centred mix.");
    }
    ImGui::Separator();
}

std::optional<AudioCoordinator::MixerCardCommand> drawCard(const AudioCoordinator::MixerCardSnapshot& card)
{
    using AC = AudioCoordinator;
    const char* name = "Card";
    const char* idTag = "card";
    switch (card.kind) {
        case AC::CardKind::Mockingboard:    name = "Mockingbd"; idTag = "mb";     break;
        case AC::CardKind::Phasor:          name = "Phasor";    idTag = "phasor"; break;
        case AC::CardKind::EchoPlus:        name = "Echo+";     idTag = "echop";  break;
        case AC::CardKind::EchoPlusTms5220: name = "Echo+ TMS"; idTag = "echotms";break;
        case AC::CardKind::Sam:             name = "S.A.M.";    idTag = "sam";    break;
        case AC::CardKind::PorteParole:     name = "Porte Parole"; idTag = "pparole"; break;
        case AC::CardKind::Alf:             name = "A.L.F.";    idTag = "alf";    break;
        case AC::CardKind::MusicSystem:     name = "MusicSystem"; idTag = "mcms"; break;
    }
    const std::string lbl =
        std::string(name) + " (S" + std::to_string(card.slot) + ")";
    // Slot-qualified so two cards of the same type keep distinct ImGui ids.
    const std::string id = std::string(idTag) + std::to_string(card.slot);
    Channel channel{card.volume, card.muted, card.peak, card.clicks};
    drawChannel(lbl.c_str(), id.c_str(), channel);
    if (channel.volume == card.volume && channel.muted == card.muted) return std::nullopt;
    return AC::MixerCardCommand{card.kind, card.slot, channel.volume, channel.muted};
}

const char* drawBank(const std::string& mode, bool viiReady, bool vii)
{
    const char* selection = nullptr;
    const char* current = mode == "auto" ? "Automatic (by machine)"
                                        : vii ? "Virtual ][" : "MAME samples";
    ImGui::SetNextItemWidth(14.0f * ImGui::GetFontSize());
    if (ImGui::BeginCombo("Drive sounds", current)) {
        if (ImGui::Selectable("Automatic (Disk II: MAME, //c: Virtual II)", mode == "auto"))
            selection = "auto";
        if (ImGui::Selectable("MAME samples", mode == "mame")) selection = "mame";
        ImGui::BeginDisabled(!viiReady);
        if (ImGui::Selectable("Virtual ][", mode == "virtual2")) selection = "virtual2";
        ImGui::EndDisabled();
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Virtual ][ plays its Disk II recordings on the\n"
                          "5.25\" and 3.5\" drives, the matrix-printer take\n"
                          "while printing, and the power switch on cold boot.\n"
                          "Those files stay on this machine — they are not\n"
                          "part of a package.");
    return selection;
}

bool drawImport(const std::string& savedFolder, std::string& folder, std::string& status)
{
    bool validate = false;
    ImGui::SameLine();
    if (ImGui::Button("Import sounds...")) {
        folder = savedFolder;
        status.clear();
        ImGui::OpenPopup("Import Virtual II sounds");
    }
    if (ImGui::BeginPopupModal("Import Virtual II sounds", nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Choose your local Virtual II sound folder.");
        ImGui::TextUnformatted("Choose a folder containing lecteur/, or Virtual ][ Contents/Resources.");
#ifdef __APPLE__
        ImGui::TextUnformatted("Virtual ][ in /Applications or ~/Applications is detected automatically.");
#endif
        ImGui::SetNextItemWidth(32.0f * ImGui::GetFontSize());
        pom2::filePathInput("Folder", folder);
        validate = ImGui::Button("Validate and use");
        ImGui::SameLine();
        if (ImGui::Button("Close")) ImGui::CloseCurrentPopup();
        if (!status.empty()) ImGui::TextUnformatted(status.c_str());
        ImGui::TextUnformatted("Sound recordings stay in your folder; they are not bundled with POM2.");
        ImGui::EndPopup();
    }
    return validate;
}

bool drawPrinterRecording(bool& recorded)
{
    const bool changed = ImGui::Checkbox("Recorded ImageWriter II sounds", &recorded);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A real ImageWriter II, recorded by Scott Lawrence\n"
                          "(CC BY): the head per print quality, line and\n"
                          "page feeds, the paper being torn off, the power\n"
                          "switch. Untick for the synthesised head — the\n"
                          "better choice for an Epson or a daisy wheel.");
    return changed;
}

std::optional<std::uint32_t> drawBuffer(const AudioCoordinator::BufferSnapshot& buf)
{
    std::optional<std::uint32_t> frames;
    ImGui::Spacing();
    ImGui::Separator();
    char current[64];
    if (buf.pinnedFrames == 0)
        std::snprintf(current, sizeof current, "Automatic (now %u frames, %.0f ms)",
                      buf.periodFrames, buf.bufferMs);
    else
        std::snprintf(current, sizeof current, "%u frames (%.0f ms)",
                      buf.periodFrames, buf.bufferMs);
    ImGui::SetNextItemWidth(14.0f * ImGui::GetFontSize());
    if (ImGui::BeginCombo("Device buffer", current)) {
        if (ImGui::Selectable("Automatic", buf.pinnedFrames == 0))
            frames = 0;
        for (uint32_t f = buf.minFrames; f && f <= buf.maxFrames; f *= 2) {
            char label[48];
            std::snprintf(label, sizeof label, "%u frames (%.0f ms)", f,
                          buf.sampleRate ? 1000.0 * f * buf.periods / buf.sampleRate : 0.0);
            if (ImGui::Selectable(label, buf.pinnedFrames == f))
                frames = f;
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "How much audio the host device holds ahead of the speakers.\n"
            "Too small for this machine and the device runs dry before its\n"
            "thread is scheduled again: a crackle no source row explains.\n"
            "Automatic starts small and doubles the buffer after three late\n"
            "callbacks in ten seconds, and remembers the result for the next\n"
            "launch. Pin a size to stop it moving (more buffer = more delay\n"
            "between a key press and its click).");
    }
    if (buf.appliesAtNextLoad && buf.nextLoadFrames != buf.periodFrames) {
        ImGui::SameLine();
        ImGui::TextDisabled("(%u frames at the next load)", buf.nextLoadFrames);
    }
    ImGui::SameLine();
    if (buf.lateCallbacks > 0) {
        ImGui::TextColored(ImVec4(0.90f, 0.75f, 0.20f, 1.0f),
                           "%llu late callbacks",
                           static_cast<unsigned long long>(buf.lateCallbacks));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Data callbacks that came later than the whole buffer\n"
                              "could last, since launch — each one was a hole in the\n"
                              "sound. A number that keeps growing at the top size means\n"
                              "the machine itself cannot keep real time.");
    } else {
        ImGui::TextDisabled("no late callback");
    }
    // The start-up warm-up (AudioWarmup.h): wide until the machine runs
    // steady, then the speaker lead and the device come down.
    if (buf.warming) {
        if (buf.targetFrames != buf.periodFrames)
            ImGui::TextDisabled("Start-up: wide (speaker lead %.0f ms, device back to %u frames when steady and quiet)",
                                buf.speakerLeadMs, buf.targetFrames);
        else
            ImGui::TextDisabled("Start-up: wide (speaker lead %.0f ms until the machine runs steady)",
                                buf.speakerLeadMs);
    } else if (buf.speakerLeadMs > 0.0) {
        ImGui::TextDisabled("Speaker lead %.0f ms", buf.speakerLeadMs);
    }
    if (buf.speakerLeadMs > 0.0) {
        ImGui::SameLine();
        ImGui::TextDisabled("(%llu re-timings, %llu toggles dropped)",
                            static_cast<unsigned long long>(buf.speakerMoves),
                            static_cast<unsigned long long>(buf.speakerDropped));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("How often the speaker moved its replay position other than by\n"
                              "playing, and how many speaker toggles it did not play, since\n"
                              "launch. A few at start-up, after a pause or a reset are normal.\n"
                              "Numbers that keep growing while a tune plays mean its tempo is\n"
                              "being bent: please report it.");
    }
    return frames;
}
} // namespace pom2::audiomixer
