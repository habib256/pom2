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

#include "VoxelSettings_ImGui.h"
#include "Mat4.h"
#include "Voxel3DRenderer.h"

#include "imgui.h"

namespace pom2 {
void drawVoxelSettings(bool& open, bool& enabled, Voxel3DRenderer& v, OrbitCamera& camera)
{
    ImGui::SetNextWindowSize(ImVec2(360, 300), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("3D Voxel View", &open)) {
        ImGui::End();
        return;
    }

    // Quick enable toggle, mirroring the View-menu item so the panel is usable
    // stand-alone. Greys out the knobs while the 3D view is off.
    ImGui::Checkbox("Enable 3D voxel view", &enabled);
    ImGui::SameLine();
    ImGui::TextDisabled("(left-drag orbit · middle-drag pan · wheel zoom)");
    ImGui::Separator();

    ImGui::BeginDisabled(!enabled);

    ImGui::SliderFloat("Voxel depth",  &v.voxelDepth, 0.0f, 12.0f, "%.1f cells", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Uniform Z-thickness of every cube (in pixel units).");
    ImGui::SliderFloat("Colour pop",   &v.colorShift, 0.0f, 24.0f, "%.1f cells", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("MicroM8 'Z-axis 3D offset': brighter pixels push\n"
                          "toward the viewer for pin-art relief. 0 = flat slab.");
    ImGui::SliderFloat("Cube fill",    &v.cubeFill,   0.2f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Footprint as a fraction of the cell. 1.0 = contiguous\n"
                          "(no gap grid — best against moiré); lower = visible gaps.");
    ImGui::SliderInt  ("Anti-alias",   &v.superSample, 1, 4, "%dx supersample", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("FBO render scale, minify-downsampled. Higher = smoother\n"
                          "edges (kills moiré) but more GPU. 1 = off.");
    ImGui::SliderFloat("Ambient",      &v.ambient,    0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Lighting floor so no cube face goes pure black.");

    ImGui::Checkbox("Mono", &v.mono);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("MicroM8 'Voxel Cube Mono' — grey output, relief kept.");
    ImGui::SameLine();
    ImGui::Checkbox("Per-colour depth", &v.perColorDepth);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Snap each pixel to the nearest lo-res palette colour and\n"
                          "drive 'Colour pop' from that — discrete, blocky relief\n"
                          "(MicroM8 per-index Z) instead of the smooth luminance field.");

    ImGui::Separator();
    if (ImGui::Button("Reset view")) {
        camera = pom2::OrbitCamera{};
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset settings")) {
        pom2::Voxel3DRenderer def;
        v.voxelDepth    = def.voxelDepth;
        v.colorShift    = def.colorShift;
        v.cubeFill      = def.cubeFill;
        v.superSample   = def.superSample;
        v.ambient       = def.ambient;
        v.mono          = def.mono;
        v.perColorDepth = def.perColorDepth;
    }

    ImGui::EndDisabled();
    ImGui::End();
}

} // namespace pom2
