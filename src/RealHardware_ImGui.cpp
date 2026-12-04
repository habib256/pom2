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

#include "RealHardware_ImGui.h"

#include "FilePathPicker.h"
#include "MediaAutosave.h"   // mediaFileIsMounted
#include "Settings.h"
#include "Utf8Path.h"
#include "imgui.h"

#include <cctype>
#include <cstdio>
#include <string>

namespace pom2 {

namespace {
// What a Super Serial Card's SW1 offers, plus the //c's and the USB speeds.
constexpr int kBauds[] = {300, 1200, 2400, 4800, 9600, 19200, 115200};

template <size_t N> void put(std::array<char, N>& dst, const std::string& s)
{
    std::snprintf(dst.data(), N, "%s", s.c_str());
}
} // namespace

RealHardwarePanel::RealHardwarePanel(const Settings& settings)
{
    put(port_, settings.getString("real_hw_port", ""));
    baud_ = settings.getInt("real_hw_baud", SerialPort::kDefaultBaud);
    if (baud_ <= 0) baud_ = SerialPort::kDefaultBaud;
    put(volume_[0], settings.getString("real_hw_volume1", ""));
    put(volume_[1], settings.getString("real_hw_volume2", ""));
    readOnly_[0] = settings.getBool("real_hw_read_only1", false);
    readOnly_[1] = settings.getBool("real_hw_read_only2", false);
    refreshPorts();
}

void RealHardwarePanel::refreshPorts() { ports_ = SerialPort::enumerate(); }

bool RealHardwarePanel::takesDrop(bool atPointer, float x, float y) const
{
    if (!shown_) return false;
    return atPointer ? (x >= x0_ && x < x1_ && y >= y0_ && y < y1_) : focused_;
}

bool RealHardwarePanel::offerVolume(const std::string& path)
{
    if (serving()) return false;
    std::string ext = utf8(fsPath(path).extension());
    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (ext != ".po" && ext != ".hdv") return false;   // what the Volumes fields take
    const size_t drive = volume_[0][0] == '\0' ? 0 : volume_[1][0] == '\0' ? 1 : 0;
    if (path.size() >= volume_[drive].size()) return false;
    put(volume_[drive], path);
    return true;
}

void RealHardwarePanel::render(bool& open, Settings& settings, bool readOnly)
{
    ImGui::SetNextWindowSize(ImVec2(620, 460), ImGuiCond_FirstUseEver);
    shown_ = false;
    if (!ImGui::Begin("Real hardware###RealHardware", &open)) { ImGui::End(); return; }
    // Where a dropped file lands (takesDrop): read now, used between frames.
    shown_   = true;
    focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    x0_ = at.x; y0_ = at.y; x1_ = at.x + size.x; y1_ = at.y + size.y;

    const bool busy = serving();
    ImGui::TextWrapped("Serve disk images to a REAL Apple II over a serial cable. The Apple "
                       "runs a VSDrive driver (A2 File Cmd's, ADTPro's) on a Super Serial Card "
                       "or a //c serial port, and sees the volumes below as two ProDOS drives.");
    ImGui::Spacing();

    // ── The port ───────────────────────────────────────────────────────
    if (busy) ImGui::BeginDisabled();
    ImGui::SetNextItemWidth(360);
    if (ImGui::BeginCombo("Serial port", port_[0] ? port_.data() : "(choose a port)")) {
        for (const auto& p : ports_) {
            const std::string label = p.description.empty() ? p.path : p.description;
            if (ImGui::Selectable(label.c_str(), p.path == port_.data())) put(port_, p.path);
        }
        if (ports_.empty()) ImGui::TextDisabled("no serial device found");
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) refreshPorts();
    ImGui::SetNextItemWidth(360);
    ImGui::InputText("Device path", port_.data(), port_.size());
    ImGui::SetNextItemWidth(160);
    if (ImGui::BeginCombo("Speed (baud)", std::to_string(baud_).c_str())) {
        for (int b : kBauds)
            if (ImGui::Selectable(std::to_string(b).c_str(), b == baud_)) baud_ = b;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("the speed set on the Apple's card, 8N1");

    // ── The volumes ────────────────────────────────────────────────────
    ImGui::SeparatorText("Volumes (ProDOS order: .po, .hdv)");
    for (size_t d = 0; d < 2; ++d) {
        ImGui::PushID(static_cast<int>(d));
        ImGui::SetNextItemWidth(360);
        ImGui::InputText(d == 0 ? "Drive 1" : "Drive 2", volume_[d].data(), volume_[d].size());
        browseFilePath(false, d == 0 ? "Choose the volume for drive 1" : "Choose the volume for drive 2",
                       "po,hdv", volume_[d]);
        ImGui::SameLine();
        ImGui::Checkbox("Read only", &readOnly_[d]);
        ImGui::PopID();
    }
    if (busy) ImGui::EndDisabled();

    // ── Start / Stop ───────────────────────────────────────────────────
    ImGui::Spacing();
    const bool ready = port_[0] != '\0' && (volume_[0][0] != '\0' || volume_[1][0] != '\0');
    if (busy) {
        if (ImGui::Button("Stop")) host_.stop();
    } else {
        if (!ready) ImGui::BeginDisabled();
        if (ImGui::Button("Start serving")) {
            AdtServer::Config c;
            c.port     = port_.data();
            c.baud     = baud_;
            c.volumes  = {std::string(volume_[0].data()), std::string(volume_[1].data())};
            c.readOnly = readOnly_;
            // Never an image the EMULATOR has in a drive: the protocol serves
            // its own copy of the file, and the two sets of writes — the real
            // Apple's and the emulated one's — would be interleaved in it.
            refusal_.clear();
            for (const std::string& v : c.volumes)
                if (!v.empty() && mediaFileIsMounted(v))
                    refusal_ = v + " is mounted in the emulator: eject it there first.";
            if (refusal_.empty()) host_.start(c);
            // The choices are kept once the user has acted on them.
            if (!readOnly && refusal_.empty()) {
                settings.setString("real_hw_port", c.port);
                settings.setInt("real_hw_baud", c.baud);
                settings.setString("real_hw_volume1", c.volumes[0]);
                settings.setString("real_hw_volume2", c.volumes[1]);
                settings.setBool("real_hw_read_only1", c.readOnly[0]);
                settings.setBool("real_hw_read_only2", c.readOnly[1]);
            }
        }
        if (!ready) ImGui::EndDisabled();
    }
    ImGui::SameLine();
    switch (host_.state()) {
    case AdtHost::State::Serving: ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1), "Serving"); break;
    case AdtHost::State::Failed:  ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1), "Stopped on an error"); break;
    case AdtHost::State::Idle:    ImGui::TextDisabled(ready ? "Stopped" : "Choose a port and a volume"); break;
    }
    if (host_.state() == AdtHost::State::Failed) ImGui::TextWrapped("%s", host_.lastError().c_str());
    if (!refusal_.empty()) ImGui::TextWrapped("%s", refusal_.c_str());
    if (!busy) ImGui::TextDisabled("The Apple's writes go into the image files, block by block.");

    // ── What has happened ──────────────────────────────────────────────
    if (const AdtServer::Counters* c = host_.counters()) {
        ImGui::SeparatorText("Activity");
        ImGui::Text("%llu request(s) answered, %llu dropped, %llu byte(s) in, %llu out",
                    static_cast<unsigned long long>(c->requests.load()),
                    static_cast<unsigned long long>(c->dropped.load()),
                    static_cast<unsigned long long>(c->bytesIn.load()),
                    static_cast<unsigned long long>(c->bytesOut.load()));
        for (const std::string& line : host_.log()) ImGui::BulletText("%s", line.c_str());
    }
    ImGui::End();
}

} // namespace pom2
