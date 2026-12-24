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

#include "HgrSpriteEditor.h"
#include "imgui.h"
#include "PaintLayout.h"
#include <algorithm>
#include <cstdio>
#include <utility>

namespace hgrsprite {

using hgrpaint::HgrColor;

HgrSpriteEditor::Frame HgrSpriteEditor::snapshotFrame() const
{
    Frame f;
    f.geo = frames_[current_].geo;
    f.width = wBytes_;
    f.rows = hRows_;
    f.ticks = frames_[current_].ticks;
    f.ink = color_;
    f.doubled = mag2_;
    f.palette = palGroup1_;
    f.dhgr = dhgrTarget_;
    f.index = dhgrColor_;
    f.image = scratch;
    return f;
}

void HgrSpriteEditor::parkFrame()
{
    flushOpenStroke();
    auto& f = frames_[current_];
    f = snapshotFrame();
    f.past = std::move(undo);
    f.future = std::move(redo);
}

void HgrSpriteEditor::activateFrame(int index)
{
    current_ = index;
    revealFrame_ = true;
    auto& f = frames_[index];
    wBytes_ = f.width;
    hRows_ = f.rows;
    mag2_ = f.doubled;
    color_ = f.ink;
    palGroup1_ = f.palette;
    dhgrTarget_ = f.dhgr;
    dhgrColor_ = f.index;
    scratch = std::move(f.image);
    undo = std::move(f.past);
    redo = std::move(f.future);
    clampGeom();
}

void HgrSpriteEditor::addFrame(bool duplicate)
{
    if (frames_.size() >= maxFrames) { status = "Frame limit reached (64)"; return; }
    auto f = snapshotFrame();
    if (!duplicate) std::fill(f.image.begin(), f.image.end(), 0);
    parkFrame();
    frames_.insert(frames_.begin()+current_+1, std::move(f));
    activateFrame(current_+1);
}

void HgrSpriteEditor::editSelection(const hgrpaint::PaintClip& clip, bool secondPage)
{
    focusRequest_ = true;
    if (frames_.size() >= maxFrames) { status = "Frame limit reached (64)"; return; }
    if (clip.blockMode || clip.w <= 0 || clip.h <= 0 || clip.w > 280 || clip.h > 192 ||
        (clip.sixteen ? clip.idx.size() : clip.px.size()) != size_t(clip.w)*clip.h) return;
    addFrame(false);
    frames_[current_].geo = {};
    wBytes_ = (clip.w+6)/7;
    hRows_ = clip.h;
    mag2_ = false;
    dhgrTarget_ = clip.sixteen;
    page2_ = secondPage;
    palGroup1_ = false;
    int first = -1;
    bool mixed = false;
    for (int y = 0; y < clip.h; ++y)
        for (int x = 0; x < clip.w; ++x) {
            const size_t i = size_t(y)*clip.w+x;
            const int v = clip.sixteen ? int(clip.idx[i]) : int(clip.px[i]);
            if (!v) continue;
            const int group = clip.sixteen ? v : clip.pal.size() == clip.px.size()
                ? int(clip.pal[i]) : int(v >= int(HgrColor::Blue));   // white has no hue to tell
            if (first < 0) first = group;
            mixed |= first != group;
            hgrpaint::plotPage(scratch.data(), x, y, HgrColor::White);
        }
    if (first >= 0) {
        if (clip.sixteen) dhgrColor_ = first;
        else palGroup1_ = first != 0;
    }
    clampGeom();
    zoomFit_ = true;
    status = mixed ? "New frame: mixed colours reduced to one sprite ink or palette" :
                     "New frame from Paint (width rounded up to 7 dots)";
}

std::string HgrSpriteEditor::encodeProject()
{
    parkFrame();
    std::string data = "P2SPR2";
    data += char(frames_.size());
    data += char(current_);
    data += char(fps_);
    data += char(loop_ | (bounce_ << 1));
    for (const auto& f : frames_) {
        data += char(f.width);
        data += char(f.rows);
        data += char(f.ticks);
        data += char(f.index);
        data += char(f.ink);
        data += char(f.doubled | (f.palette << 1) | (f.dhgr << 2));
        const auto& g = f.geo;
        for (int v : {g.px,g.py,g.x,g.y,g.w,g.h}) {
            data += char(v & 255);
            data += char(v >> 8);
        }
        std::vector<uint8_t> raw(size_t(f.width)*f.rows);
        extract(f.image.data(), 0, 0, f.width, f.rows, raw.data());
        data.append(reinterpret_cast<const char*>(raw.data()), raw.size());
    }
    activateFrame(current_);
    return data;
}

bool HgrSpriteEditor::decodeProject(const std::string& data)
{
    const bool geometry = data.compare(0, 6, "P2SPR2") == 0;
    if (data.size() < 10 || (!geometry && data.compare(0, 6, "P2SPR1"))) return false;
    size_t pos = 6;
    auto read = [&]() -> int { return uint8_t(data[pos++]); };
    const int count = read(), selected = read(), fps = read(), play = read();
    if (count > maxFrames || selected >= count || fps < 1 || fps > 60 || play > 3) return false;
    std::vector<Frame> loaded(count);
    for (auto& f : loaded) {
        if (data.size()-pos < 6) return false;
        f.width = read();
        f.rows = read();
        f.ticks = read();
        f.index = read();
        f.ink = HgrColor(read());
        const int flags = read();
        const size_t size = size_t(f.width)*f.rows;
        if (!f.width || f.width > kByteCols || !f.rows || f.rows > kRows ||
            !f.ticks || f.ticks > 60 || f.index > 15 || f.ink > HgrColor::Orange ||
            flags > 7 || data.size()-pos < size) return false;
        if (geometry) {
            if (data.size()-pos < size+12) return false;
            auto word = [&]() { const int lo = read(); return lo + 256*read(); };
            f.geo = {word(),word(),word(),word(),word(),word()};
            if (!f.geo.valid(7*f.width, f.rows)) return false;
        }
        f.doubled = flags & 1;
        f.palette = flags & 2;
        f.dhgr = flags & 4;
        f.image.assign(hgrpaint::kHiresSize, 0);
        stamp(reinterpret_cast<const uint8_t*>(data.data()+pos), f.width, f.rows, 0, 0,
              [&](int off, uint8_t value) { f.image[off] = value; });
        pos += size;
    }
    if (pos != data.size()) return false;
    flushOpenStroke();
    frames_ = std::move(loaded);
    playing_ = false;
    preview_ = selected;
    activateFrame(selected);
    fps_ = fps;
    loop_ = play & 1;
    bounce_ = play & 2;
    zoomFit_ = true;
    status = "Opened sprite frames";
    return true;
}


std::string HgrSpriteEditor::exportTables(size_t& cost, bool measureOnly)
{
    const int phases = phaseMode_ == 0 ? 1 : phaseMode_ == 1 ? 7 : 14;
    auto name = sanitizeAsmName(asmName_);
    if (format_ == 2) {
        // [B] Merlin's manual (textfiles.com/apple/DOCUMENTATION/merlin.docs1,
        // a transcription; its version is not stated): "The maximum allowable
        // label length is 13 characters". "sprite_f0_s0_data" is 17, and the
        // same as its mask's over the first 13. [F] What each version does
        // with a longer one: settled by assembling an export under Merlin 8.
        const int lastFrame = allFrames_ ? int(frames_.size()) - 1 : current_;
        const size_t tail = 5 + std::to_string(lastFrame).size() + std::to_string(phases-1).size();   // _f0s0d
        name.resize(std::min(name.size(), 13 - tail));
        while (name.size() > 1 && name.back() == '_') name.pop_back();
    }
    std::string out;
    cost = 0;
    const bool binary = format_ == 3;
    if (!binary && !measureOnly)
        out = "; POM2 HGR. Phase = X mod " + std::to_string(phases) +
              ", byte column = X / 7." + (maskMode_ ? " Draw (screen AND mask) OR data.\n" : " Data only.\n");
    const auto active = snapshotFrame();
    for (size_t i = 0; i < frames_.size(); ++i) {
        if (!allFrames_ && int(i) != current_) continue;
        const auto& f = int(i) == current_ ? active : frames_[i];
        if (f.dhgr || (phases == 14 && !f.doubled)) { cost = 0; return {}; }
        const int width = f.width * (f.doubled ? 2 : 1);
        const int rows = f.rows * (f.doubled ? 2 : 1);
        const int stride = width + (phases > 1);
        cost += size_t(stride)*rows*phases*(maskMode_ ? 2 : 1);
        if (!binary && f.geo.defined()) {
            cost += 12;
            if (!measureOnly) out += f.geo.assembly(name + "_f" + std::to_string(i) +
                (format_ == 2 ? "g" : "_geo"), format_, f.doubled ? 2 : 1);
        }
        if (measureOnly) continue;
        std::vector<uint8_t> bytes;
        int w, h;
        rasterize(f.image, f.width, f.rows, f.doubled, f.ink, f.palette, bytes, w, h);
        if (!binary) out += "\n; Frame " + std::to_string(i+1) + ", " + std::to_string(rows) +
                            " rows of " + std::to_string(stride) + " bytes, " +
                            std::to_string(f.ticks) + " ticks at " + std::to_string(fps_) + " Hz\n";
        for (int phase = 0; phase < phases; ++phase) {
            auto shifted = shiftSprite(bytes, width, rows, phase, phases, maskMode_ == 2);
            const auto prefix = name + "_f" + std::to_string(i) + (format_ == 2 ? "s" : "_s") + std::to_string(phase);
            const auto emit = [&](const char* suffix, const std::vector<uint8_t>& table) {
                if (binary) {
                    out.append(reinterpret_cast<const char*>(table.data()), table.size());
                    return;
                }
                out += prefix + suffix + (format_ == 2 ? "\n" : ":\n");
                const char* directive = format_ == 0 ? " .byte " : format_ == 1 ? " !byte " : " DFB ";
                constexpr char hex[] = "0123456789ABCDEF";
                for (size_t n = 0; n < table.size(); ++n) {
                    if (n%stride == 0 || n%stride%12 == 0) out += directive;
                    else out += ',';
                    out += '$';
                    out += hex[table[n] >> 4];
                    out += hex[table[n] & 15];
                    if (n%stride == size_t(stride-1) || n%stride%12 == 11) out += '\n';
                }
            };
            emit(format_ == 2 ? "d" : "_data", shifted.pixels);
            if (maskMode_) emit(format_ == 2 ? "m" : "_mask", shifted.mask);
        }
    }
    return out;
}

// Ghost dots show through blank areas of the current image. Bound geometry
// just as the main shape canvas does for WebGL's 16-bit index buffer.
void HgrSpriteEditor::renderOnion(float x, float y, float cell)
{
    const auto& f = frames_[current_-1];
    auto* dl = ImGui::GetWindowDrawList();
    const int dx = frames_[current_].geo.px - f.geo.px;
    const int dy = frames_[current_].geo.py - f.geo.py;
    int budget = 1800;
    for (int r = std::max(0, dy); r < std::min(hRows_, f.rows+dy); ++r)
        for (int c = std::max(0, dx); c < std::min(wpx(), f.width*7+dx); ++c) {
            if (!hgrpaint::pixelOn(f.image.data(), c-dx, r-dy) || hgrpaint::pixelOn(scratch.data(), c, r)) continue;
            dl->AddRectFilled({x+c*cell,y+r*cell}, {x+(c+1)*cell,y+(r+1)*cell}, IM_COL32(78,180,255,124));
            if (!--budget) return;
        }
}


void HgrSpriteEditor::renderStudio()
{
    renderSheet();
    constexpr auto framesTitle = "Sprite frames";
    constexpr auto exportTitle = "HGR sprite tables";
    if (framesOpen_) {
        framesOpen_ = playing_ = false;
        revealFrame_ = true;
        preview_ = current_;
        ImGui::OpenPopup(framesTitle);
    }
    if (exportOpen_) {
        exportOpen_ = false;
        if (!mag2_ && phaseMode_ == 2) phaseMode_ = 1;
        ImGui::OpenPopup(exportTitle);
    }
    const auto size = ImGui::GetMainViewport()->WorkSize;
    const float row = ImGui::GetFrameHeightWithSpacing();
    const float panelW = std::min(std::max(492.f, 31*ImGui::GetFontSize()), size.x);
    ImGui::SetNextWindowSize({panelW,std::min(246.f+16*row, size.y)}, ImGuiCond_Appearing);
    bool open = true;
    if (ImGui::BeginPopupModal(framesTitle, &open)) {
        // Each optional neighbour measures the remaining row, including
        // at large UI scales and in a narrow viewport.
        auto beside = [](float itemWidth) {
            hgrpaint::layout::Flow rowFlow;
            rowFlow.follow();
            rowFlow.next(itemWidth);
        };
        using hgrpaint::layout::buttonWidth;
        using hgrpaint::layout::checkboxWidth;
        const int count = int(frames_.size());
        const auto active = snapshotFrame();
        const auto at = [&](int i) -> const Frame& { return i == current_ ? active : frames_[i]; };
        const double now = ImGui::GetTime();
        if (playing_ && now >= nextFrame_) {
            if (preview_+direction_ >= count || preview_+direction_ < 0) {
                if (bounce_ && count > 1 && (loop_ || direction_ > 0)) direction_ *= -1;
                else if (!loop_) playing_ = false;
            }
            if (playing_) preview_ = (preview_+direction_+count)%count;
            nextFrame_ = now + double(at(preview_).ticks)/fps_;
        }
        // Fit one pivot-relative box for the animation, otherwise differing
        // frame sizes would move the anchor or change scale on every tick.
        int leftEdge = 0, top = 0, rightEdge = 0, bottom = 0;
        for (int i = 0; i < count; ++i) {
            const auto& f = at(i);
            const int factor = f.doubled && !f.dhgr ? 2 : 1;
            leftEdge = std::max(leftEdge, f.geo.px*factor);
            top = std::max(top, f.geo.py*factor);
            rightEdge = std::max(rightEdge, (f.width*7-f.geo.px)*factor);
            bottom = std::max(bottom, (f.rows-f.geo.py)*factor);
        }
        const auto thumb = [&](int index, ImVec2 origin, float w, float h, int resolution) {
            const auto& f = at(index);
            auto* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(origin, {origin.x+w,origin.y+h}, IM_COL32(13,16,22,255));
            const int cols = f.width*7;
            const bool large = resolution > 32;
            const auto& g = f.geo;
            const float factor = f.doubled && !f.dhgr ? 2.f : 1.f;
            const float unit = std::min((w-10)/(leftEdge+rightEdge), (h-10)/(top+bottom));
            const float scale = large ? unit*factor : std::min(w/cols, h/f.rows);
            const float x = origin.x + (large ? (w+(leftEdge-rightEdge)*unit)/2 - g.px*scale : (w-cols*scale)/2);
            const float y = origin.y + (large ? (h+(top-bottom)*unit)/2 - g.py*scale : (h-f.rows*scale)/2);
            const int step = std::max(1, (std::max(cols,f.rows)+resolution-1)/resolution);
            for (int r = 0; r < f.rows; r += step)
                for (int c = 0; c < cols; c += step) {
                    bool lit = false;
                    for (int j = r; !lit && j < std::min(f.rows,r+step); ++j)
                        for (int k = c; k < std::min(cols,c+step); ++k)
                            if (hgrpaint::pixelOn(f.image.data(), k, j)) { lit = true; break; }
                    if (lit) dl->AddRectFilled({x+c*scale,y+r*scale},
                        {x+std::min(c+step,cols)*scale,y+std::min(r+step,f.rows)*scale},
                        IM_COL32(229,236,245,255));
                }
            if (large) {
                if (g.w) dl->AddRect({x+g.x*scale,y+g.y*scale},
                    {x+(g.x+g.w)*scale,y+(g.y+g.h)*scale}, IM_COL32(69,224,161,255), 0, 0, 2.f);
                const float cx = x+g.px*scale, cy = y+g.py*scale;
                const auto mark = IM_COL32(255,131,75,255);
                dl->AddLine({cx-5,cy},{cx+5,cy},mark,2.f);
                dl->AddLine({cx,cy-5},{cx,cy+5},mark,2.f);
            }
            if (index == current_) dl->AddRect(origin,{origin.x+w,origin.y+h},IM_COL32(255,185,63,255));
        };
        ImGui::TextWrapped("Shape preview   %d/%d    %d x %d dots", preview_+1, count,
                    at(preview_).width*7, at(preview_).rows);
        const float width = ImGui::GetContentRegionAvail().x;
        thumb(preview_, ImGui::GetCursorScreenPos(), width, 130, 80);
        ImGui::Dummy({width,130});
        if (ImGui::Button(playing_ ? "Pause" : "Play")) {
            playing_ = !playing_;
            if (playing_) {
                direction_ = 1;
                if (preview_ == count-1) preview_ = 0;
                nextFrame_ = now + double(at(preview_).ticks)/fps_;
            }
        }
        beside(checkboxWidth("Loop"));
        ImGui::Checkbox("Loop", &loop_);
        beside(checkboxWidth("Ping-pong"));
        ImGui::Checkbox("Ping-pong", &bounce_);
        ImGui::SetNextItemWidth(std::max(60.f, ImGui::GetContentRegionAvail().x -
            ImGui::CalcTextSize("Ticks").x - ImGui::GetStyle().ItemInnerSpacing.x - 4));
        ImGui::SliderInt("FPS", &fps_, 1, 60, "%d", ImGuiSliderFlags_AlwaysClamp);
        ImGui::BeginChild("##frames", {0, 62+row+ImGui::GetStyle().ScrollbarSize}, false, ImGuiWindowFlags_HorizontalScrollbar);
        int select = -1;
        for (int i = 0; i < count; ++i) {
            ImGui::PushID(i);
            if (i) ImGui::SameLine();
            ImGui::BeginGroup();
            const auto pos = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##preview", {60,46})) select = i;
            if (revealFrame_ && i == current_) ImGui::SetScrollHereX();
            if (ImGui::IsItemVisible()) thumb(i, pos, 60, 46, 22);
            ImGui::Text("%02d", i+1);
            ImGui::EndGroup();
            ImGui::PopID();
        }
        ImGui::EndChild();
        revealFrame_ = false;
        if (select >= 0) {
            playing_ = false;
            parkFrame();
            activateFrame(select);
            preview_ = select;
        }
        ImGui::Text("Editing frame %d", current_+1);
        beside(checkboxWidth("Onion skin"));
        ImGui::Checkbox("Onion skin", &onion_);
        ImGui::SetNextItemWidth(std::max(60.f, ImGui::GetContentRegionAvail().x -
            ImGui::CalcTextSize("Ticks").x - ImGui::GetStyle().ItemInnerSpacing.x - 4));
        ImGui::SliderInt("Ticks", &frames_[current_].ticks, 1, 60, "%d", ImGuiSliderFlags_AlwaysClamp);
        auto& g = frames_[current_].geo;
        auto pair = [&](const char* label, int& x, int& y) {
            int v[] = {x, y};
            ImGui::SetNextItemWidth(std::max(80.f, ImGui::GetContentRegionAvail().x -
                ImGui::CalcTextSize("Pivot X / Y").x - ImGui::GetStyle().ItemInnerSpacing.x - 4));
            if (ImGui::InputInt2(label, v)) {
                x = v[0]; y = v[1];
                g.fit(wpx(), hRows_);
            }
        };
        ImGui::BeginDisabled(playing_);
        pair("Pivot X / Y", g.px, g.py);
        if (ImGui::Button("Bottom centre")) { g.px = wpx()/2; g.py = hRows_-1; }
        beside(buttonWidth("Top left"));
        if (ImGui::Button("Top left")) g.px = g.py = 0;
        beside(checkboxWidth("Collision"));
        bool box = g.w > 0;
        if (ImGui::Checkbox("Collision", &box)) {
            g.x = g.y = 0;
            g.w = box ? wpx() : 0;
            g.h = box ? hRows_ : 0;
        }
        if (box) {
            pair("Box X / Y", g.x, g.y);
            pair("Box W / H", g.w, g.h);
        }
        ImGui::EndDisabled();
        ImGui::BeginDisabled(count >= maxFrames);
        const bool blank = ImGui::Button("New");
        beside(buttonWidth("Duplicate"));
        const bool duplicate = ImGui::Button("Duplicate");
        ImGui::EndDisabled();
        beside(buttonWidth("Earlier"));
        ImGui::BeginDisabled(current_ == 0);
        const bool left = ImGui::Button("Earlier");
        ImGui::EndDisabled();
        beside(buttonWidth("Later"));
        ImGui::BeginDisabled(current_+1 == count);
        const bool right = ImGui::Button("Later");
        ImGui::EndDisabled();
        if (blank || duplicate) addFrame(duplicate);
        if (left || right) {
            const int dest = current_ + (left ? -1 : 1);
            std::swap(frames_[current_], frames_[dest]);
            current_ = dest;
            revealFrame_ = true;
        }
        if (blank || duplicate || left || right) {
            playing_ = false;
            preview_ = current_;
        }
        ImGui::BeginDisabled(frames_.size() == 1);
        if (ImGui::Button("Delete...")) ImGui::OpenPopup("Delete frame?");
        ImGui::EndDisabled();
        if (ImGui::BeginPopupModal("Delete frame?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Remove frame %d and its history?", current_+1);
            if (ImGui::Button("Remove")) {
                flushOpenStroke();
                frames_.erase(frames_.begin()+current_);
                activateFrame(std::min(current_, int(frames_.size())-1));
                preview_ = current_;
                playing_ = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        beside(buttonWidth("Edit frame"));
        if (ImGui::Button("Edit frame")) ImGui::CloseCurrentPopup();
        ImGui::Separator();
        if (ImGui::Button("Save set")) {
            ImGui::CloseCurrentPopup();
            openFileBrowser(FileAction::SaveSet);
        }
        beside(buttonWidth("Sheet..."));
        if (ImGui::Button("Sheet...")) {
            ImGui::CloseCurrentPopup();
            openFileBrowser(FileAction::LoadSheet);
        }
        beside(buttonWidth("Open set..."));
        if (ImGui::Button("Open set...")) ImGui::OpenPopup("Replace frames?");
        bool load = false;
        if (ImGui::BeginPopupModal("Replace frames?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Opening a set replaces all current frames and undo histories.");
            if (ImGui::Button("Choose file")) { load = true; ImGui::CloseCurrentPopup(); }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (load) { ImGui::CloseCurrentPopup(); openFileBrowser(FileAction::LoadSet); }
        ImGui::EndPopup();
    }
    open = true;
    ImGui::SetNextWindowSize({panelW,std::min(180.f+12*row,size.y)}, ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal(exportTitle, &open)) {
        ImGui::InputText("Label", asmName_, sizeof asmName_);
        ImGui::Combo("Format", &format_, "ca65\0ACME\0Merlin\0Binary\0");
        ImGui::Combo("Shifts", &phaseMode_, "Original\0Seven dot offsets\0Fourteen colour phases (2x)\0");
        ImGui::Combo("Mask", &maskMode_, "None\0Transparent\0Opaque rectangle\0");
        ImGui::Checkbox("All frames", &allFrames_);
        size_t cost;
        exportTables(cost, true);
        ImGui::Separator();
        ImGui::Text("Current shape: %d bytes", wBytes_*hRows_);
        ImGui::Text("Tables: %zu bytes", cost);
        if (!cost) ImGui::TextWrapped("Choose HGR frames only. Fourteen phases require doubled frames.");
        else {
            const int phases = phaseMode_ == 0 ? 1 : phaseMode_ == 1 ? 7 : 14;
            inspectPhase_ = std::min(inspectPhase_, phases-1);
            if (phases > 1)
                ImGui::SliderInt("Phase", &inspectPhase_, 0, phases-1, "%d", ImGuiSliderFlags_AlwaysClamp);
            std::vector<uint8_t> raw;
            int w, h;
            buildSpriteBytes(raw, w, h);
            const auto v = shiftSprite(raw, w, h, inspectPhase_, phases, maskMode_ == 2);
            const int stride = w + (phases > 1);
            ImGui::Text("Frame %d    %d bytes/row x %d rows", current_+1, stride, h);
            const auto preview = [&](const std::vector<uint8_t>& bits, const char* heading, ImU32 ink) {
                ImGui::BeginGroup();
                ImGui::TextDisabled("%s", heading);
                const auto p = ImGui::GetCursorScreenPos();
                const float pane = (ImGui::GetWindowWidth()-60)*0.5f;
                const float cell = std::min(pane/(stride*7), 84.f/h);
                auto* draw = ImGui::GetWindowDrawList();
                draw->AddRectFilled(p, {p.x+pane,p.y+84}, IM_COL32(13,16,22,255));
                const float x = p.x+(pane-stride*7*cell)/2, y = p.y+(84-h*cell)/2;
                for (int r = 0; r < h; ++r) {
                    const auto on = [&](int c) { return bits[r*stride+c/7] & (1 << (c%7)); };
                    for (int c = 0; c < stride*7;) {
                        if (!on(c)) { ++c; continue; }
                        const int first = c++;
                        while (c < stride*7 && on(c)) ++c;
                        draw->AddRectFilled({x+first*cell,y+r*cell}, {x+c*cell,y+(r+1)*cell}, ink);
                    }
                }
                ImGui::Dummy({pane,84});
                ImGui::EndGroup();
            };
            // At most 2 x 5,600 quads in this popup, including noisy masks.
            if (stride*7*h <= 11200) {
                preview(v.pixels, "Data", IM_COL32(245,198,116,255));
                if (maskMode_) {
                    ImGui::SameLine();
                    preview(v.mask, "Mask (keep)", IM_COL32(130,210,210,255));
                }
            }
            ImGui::TextWrapped(maskMode_ ? "Data then mask per phase. Draw (screen AND mask) OR data."
                                         : "Data only, one table per phase.");
            if (cost > 65536) ImGui::TextWrapped("Over 64 KiB. Load the tables in parts.");
            if (ImGui::Button("Export")) {
                pendingExport_ = exportTables(cost, false);
                ImGui::CloseCurrentPopup();
                openFileBrowser(FileAction::Tables);
            }
        }
        ImGui::EndPopup();
    }
}

} // namespace hgrsprite
