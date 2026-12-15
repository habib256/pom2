// SPDX-License-Identifier: GPL-3.0-or-later
#include "HgrSpriteEditor.h"
#include "HgrConvert.h"
#include "imgui.h"
#include <algorithm>
#include <cstdio>

namespace hgrsprite {

bool HgrSpriteEditor::Geometry::valid(int cols, int rows) const
{
    return px >= 0 && px < cols && py >= 0 && py < rows &&
        ((!x && !y && !w && !h) || (x >= 0 && y >= 0 && w > 0 && h > 0 &&
                                    w <= cols-x && h <= rows-y));
}

void HgrSpriteEditor::Geometry::fit(int cols, int rows)
{
    px = std::clamp(px, 0, cols-1);
    py = std::clamp(py, 0, rows-1);
    if (w <= 0 || h <= 0) { x = y = w = h = 0; return; }
    x = std::clamp(x, 0, cols-1);
    y = std::clamp(y, 0, rows-1);
    w = std::min(w, cols-x);
    h = std::min(h, rows-y);
}

std::string HgrSpriteEditor::Geometry::assembly(const std::string& label, int format, int factor) const
{
    if (!defined()) return {};
    std::string text = "\n; Signed LE16: origin DX,DY, collision DX,DY,W,H relative to pivot\n";
    text += label + (format == 2 ? "\n" : ":\n");
    const char* directive = format == 0 ? ".byte" : format == 1 ? "!byte" : "DFB";
    for (int v : {-px, -py, x-px, y-py, w, h}) {
        const auto word = uint16_t(v * factor);
        char line[32];
        std::snprintf(line, sizeof line, " %s $%02X,$%02X\n", directive,
                      unsigned(word & 255), unsigned(word >> 8));
        text += line;
    }
    return text;
}

bool HgrSpriteEditor::loadSheet(const std::string& path)
{
    Sheet next;
    if (!hgrpaint::decodeImageFile(path, next.width, next.height, next.rgba, status))
        return false;
    next.cellW = std::min(wpx(), next.width);
    next.cellH = std::min(hRows_, next.height);
    sheet_ = std::move(next);
    playing_ = false;
    sheetOpen_ = true;
    return true;
}

bool HgrSpriteEditor::sliceSheet(std::vector<Frame>& result) const
{
    const auto& s = sheet_;
    if (s.width < 1 || s.height < 1 || s.width > 2048 || s.height > 2048 ||
        s.rgba.size() != size_t(s.width)*s.height*4 ||
        s.cellW < 1 || s.cellW > 280 || s.cellH < 1 || s.cellH > 192 ||
        s.gapX < 0 || s.gapY < 0 || s.gapX > 2048 || s.gapY > 2048 ||
        s.startX < 0 || s.startX > s.width-s.cellW ||
        s.startY < 0 || s.startY > s.height-s.cellH ||
        s.threshold < 1 || s.threshold > 255) return false;
    const int dx = s.cellW+s.gapX, dy = s.cellH+s.gapY;
    const int nx = 1+(s.width-s.startX-s.cellW)/dx;
    const int ny = 1+(s.height-s.startY-s.cellH)/dy;
    if (nx*ny > maxFrames) return false;
    std::vector<Frame> frames(nx*ny);
    for (int i = 0; i < nx*ny; ++i) {
        const int ox = s.startX + (s.columns ? i/ny : i%nx)*dx;
        const int oy = s.startY + (s.columns ? i%ny : i/nx)*dy;
        auto& f = frames[i];
        f.width = (s.cellW+6)/7;
        f.rows = s.cellH;
        f.image.assign(hgrpaint::kHiresSize, 0);
        for (int y = 0; y < s.cellH; ++y)
            for (int x = 0; x < s.cellW; ++x) {
                const auto* p = &s.rgba[4*((oy+y)*s.width+ox+x)];
                const int intensity = std::max({p[0],p[1],p[2]});
                const int value = s.source == 2 ? 255 : s.source == 1 ? 255-intensity : intensity;
                if (value*p[3] >= 255*s.threshold)
                    hgrpaint::plotPage(f.image.data(), x, y, hgrpaint::HgrColor::White);
            }
    }
    result = std::move(frames);
    return true;
}

void HgrSpriteEditor::renderSheet()
{
    constexpr auto title = "Import sprite sheet";
    if (sheetOpen_) { ImGui::OpenPopup(title); sheetOpen_ = false; }
    const auto size = ImGui::GetMainViewport()->WorkSize;
    const float row = ImGui::GetFrameHeightWithSpacing();
    ImGui::SetNextWindowSize({std::min(size.x, std::max(560.f, 24*ImGui::GetFontSize())),
                              std::min(size.y, 220.f+14*row)}, ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(title)) return;
    auto& s = sheet_;
    ImGui::TextWrapped("%d x %d pixels   /   Complete cells only   /   Up to 64 frames", s.width, s.height);
    ImGui::PushItemWidth(std::max(80.f, ImGui::GetContentRegionAvail().x -
        ImGui::CalcTextSize("Start X / Y").x - ImGui::GetStyle().ItemInnerSpacing.x - 10));
    auto pair = [&s](const char* label, int& x, int& y, int lo, int mx, int my) {
        int v[] = {x, y};
        if (ImGui::InputInt2(label, v)) {
            s.dirty = true;
            x = std::clamp(v[0], lo, mx);
            y = std::clamp(v[1], lo, my);
        }
    };
    pair("Cell W / H", s.cellW, s.cellH, 1, 280, 192);
    pair("Start X / Y", s.startX, s.startY, 0, s.width-1, s.height-1);
    pair("Gap X / Y", s.gapX, s.gapY, 0, s.width, s.height);
    s.dirty |= ImGui::Combo("Shape", &s.source, "Light on dark\0Dark on light\0Alpha only\0");
    s.dirty |= ImGui::SliderInt("Threshold", &s.threshold, 1, 255, "%d", ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopItemWidth();
    s.dirty |= ImGui::Checkbox("Columns first", &s.columns);
    auto& frames = s.preview;
    if (s.dirty) {
        if (!sliceSheet(frames)) frames.clear();
        s.dirty = false;
    }
    const bool ready = !frames.empty();
    if (ready)
        ImGui::TextWrapped("%zu frames   /   %d x %d dots with right padding", frames.size(), frames.front().width*7, s.cellH);
    else ImGui::TextWrapped("Adjust the grid to fit between 1 and 64 complete cells.");
    const float footer = 3*ImGui::GetFrameHeightWithSpacing();
    ImGui::BeginChild("##sheetOrder", {0, std::max(80.f, ImGui::GetContentRegionAvail().y-footer)}, true);
    const int cols = std::max(1, int(ImGui::GetContentRegionAvail().x / (66.f+ImGui::GetStyle().ItemSpacing.x)));
    for (int i = 0; i < int(frames.size()); ++i) {
        if (i%cols) ImGui::SameLine();
        ImGui::BeginGroup();
        const auto p = ImGui::GetCursorScreenPos();
        ImGui::Dummy({66,50});
        if (ImGui::IsItemVisible()) {
            auto* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(p,{p.x+66,p.y+50},IM_COL32(13,16,22,255));
            const float scale = std::min(64.f/s.cellW, 48.f/s.cellH);
            const float left = p.x+(66-s.cellW*scale)/2, top = p.y+(50-s.cellH*scale)/2;
            // Keep the preview below the 16-bit vertex limit on WebGL.
            const int step = std::max(1, (std::max(s.cellW,s.cellH)+13)/14);
            for (int y = 0; y < s.cellH; y += step)
                for (int x = 0; x < s.cellW; x += step) {
                    const int x2 = std::min(x+step,s.cellW), y2 = std::min(y+step,s.cellH);
                    bool on = false;
                    for (int r = y; !on && r < y2; ++r)
                        for (int c = x; c < x2; ++c)
                            if (hgrpaint::pixelOn(frames[i].image.data(),c,r)) { on = true; break; }
                    if (on) dl->AddRectFilled({left+x*scale,top+y*scale},{left+x2*scale,top+y2*scale},
                                              IM_COL32(230,239,250,255));
                }
        }
        ImGui::Text("%02d", i+1);
        ImGui::EndGroup();
    }
    ImGui::EndChild();
    ImGui::TextWrapped("Replacing the set removes the current frames and their undo histories.");
    ImGui::BeginDisabled(!ready);
    if (ImGui::Button("Replace frames")) {
        flushOpenStroke();
        frames_ = std::move(frames);
        preview_ = 0;
        activateFrame(0);
        zoomFit_ = framesOpen_ = true;
        status = "Imported " + std::to_string(frames_.size()) + " frames";
        sheet_ = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    if (ImGui::GetItemRectSize().x + ImGui::GetStyle().ItemSpacing.x +
        ImGui::CalcTextSize("Cancel").x + 2*ImGui::GetStyle().FramePadding.x <= ImGui::GetContentRegionAvail().x)
        ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        sheet_ = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
} // namespace hgrsprite
