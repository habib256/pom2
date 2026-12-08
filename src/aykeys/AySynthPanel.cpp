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

// AySynthPanel — see the header.

#include "aykeys/AySynthPanel.h"

#include <algorithm>
#include <cmath>

namespace aykeys::panel {

namespace {

constexpr float kCapWidth  = 2.4f;    // a button cap, em
constexpr float kCapHeight = 1.5f;
constexpr float kKnobRadius = 0.85f;
constexpr float kPi = 3.14159265f;

constexpr ImU32 kPanelTop    = IM_COL32(46, 48, 53, 255);
constexpr ImU32 kPanelBottom = IM_COL32(30, 31, 35, 255);
constexpr ImU32 kInk         = IM_COL32(30, 30, 34, 255);     // a glyph printed on a cap

float silkPx() { return ImGui::GetFontSize() * kSilkScale; }

ImVec2 lineSize(float px, const char* begin, const char* end)
{
    return ImGui::GetFont()->CalcTextSizeA(px, 1.0e9f, 0.0f, begin, end);
}

const char* lineEnd(const char* p)
{
    while (*p && *p != '\n') ++p;
    return p;
}

}  // namespace

float em(float n) { return ImGui::GetFontSize() * n; }

ImU32 shade(ImU32 c, float f)
{
    const auto ch = [&](int shift) {
        const float v = static_cast<float>((c >> shift) & 0xFF) * f;
        return static_cast<ImU32>(std::clamp(v, 0.0f, 255.0f)) << shift;
    };
    return ch(IM_COL32_R_SHIFT) | ch(IM_COL32_G_SHIFT) | ch(IM_COL32_B_SHIFT) | (c & IM_COL32_A_MASK);
}

ImU32 blend(ImU32 a, ImU32 b, float t)
{
    const auto ch = [&](int shift) {
        const float x = static_cast<float>((a >> shift) & 0xFF), y = static_cast<float>((b >> shift) & 0xFF);
        return static_cast<ImU32>(std::clamp(x + (y - x) * t, 0.0f, 255.0f)) << shift;
    };
    return ch(IM_COL32_R_SHIFT) | ch(IM_COL32_G_SHIFT) | ch(IM_COL32_B_SHIFT) | ch(IM_COL32_A_SHIFT);
}

// ── lettering ──────────────────────────────────────────────────────────

ImVec2 silkSize(const char* text)
{
    ImVec2 size(0.0f, 0.0f);
    for (const char* p = text;; ) {
        const char* e = lineEnd(p);
        size.x = std::max(size.x, lineSize(silkPx(), p, e).x);
        size.y += silkPx();
        if (!*e) break;
        p = e + 1;
    }
    return size;
}

void silkText(ImDrawList* dl, float centreX, float bottomY, ImU32 colour, const char* text)
{
    float y = bottomY - silkSize(text).y;
    for (const char* p = text;; ) {
        const char* e = lineEnd(p);
        const float w = lineSize(silkPx(), p, e).x;
        dl->AddText(ImGui::GetFont(), silkPx(), ImVec2(std::floor(centreX - w * 0.5f), std::floor(y)), colour, p, e);
        y += silkPx();
        if (!*e) break;
        p = e + 1;
    }
}

void scaledText(ImDrawList* dl, ImVec2 pos, float scale, ImU32 colour, const char* text)
{
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * scale, ImVec2(std::floor(pos.x), std::floor(pos.y)),
                colour, text);
}

float scaledTextWidth(float scale, const char* text)
{
    return lineSize(ImGui::GetFontSize() * scale, text, nullptr).x;
}

void marqueeText(ImDrawList* dl, ImVec2 pos, float width, ImU32 colour, const char* text, double seconds)
{
    const float textW = ImGui::CalcTextSize(text).x;
    const ImVec2 at(std::floor(pos.x), std::floor(pos.y));
    dl->PushClipRect(at, ImVec2(at.x + width, at.y + ImGui::GetFontSize() * 1.2f), true);
    if (textW <= width) {
        dl->AddText(at, colour, text);
    } else {
        // Hold, then run the text and a gap through the field, and again.
        const double hold = 1.5, speed = em(2.6f), lap = (textW + em(3.0f)) / speed;
        const double phase = std::fmod(std::max(0.0, seconds), hold + lap) - hold;
        const float shift = phase > 0.0 ? std::floor(static_cast<float>(phase * speed)) : 0.0f;
        dl->AddText(ImVec2(at.x - shift, at.y), colour, text);
        dl->AddText(ImVec2(at.x - shift + textW + em(3.0f), at.y), colour, text);
    }
    dl->PopClipRect();
}

// ── the instrument's body ──────────────────────────────────────────────

namespace {

/// One wooden end cheek: a warm gradient, a deterministic grain, a bevel.
void cheek(ImDrawList* dl, ImVec2 min, ImVec2 max)
{
    const float w = max.x - min.x;
    if (w < 2.0f) return;
    const ImU32 dark = IM_COL32(74, 44, 24, 255), light = IM_COL32(128, 80, 44, 255);
    const float mid = min.x + w * 0.45f;
    dl->AddRectFilledMultiColor(min, ImVec2(mid, max.y), dark, light, light, dark);
    dl->AddRectFilledMultiColor(ImVec2(mid, min.y), max, light, dark, dark, light);
    // Grain: thin vertical streaks at fixed fractions of the width.
    static const float kGrain[] = { 0.12f, 0.21f, 0.34f, 0.40f, 0.57f, 0.66f, 0.79f, 0.88f };
    for (int i = 0; i < IM_ARRAYSIZE(kGrain); ++i) {
        const float x = std::floor(min.x + w * kGrain[i]) + 0.5f;
        dl->AddLine(ImVec2(x, min.y), ImVec2(x, max.y),
                    (i & 1) ? IM_COL32(40, 22, 10, 70) : IM_COL32(190, 130, 80, 40));
    }
    dl->AddLine(ImVec2(min.x + 0.5f, min.y), ImVec2(min.x + 0.5f, max.y), IM_COL32(170, 115, 70, 120));
    dl->AddLine(ImVec2(max.x - 0.5f, min.y), ImVec2(max.x - 0.5f, max.y), IM_COL32(20, 10, 4, 200));
}

}  // namespace

void chassis(ImDrawList* dl, ImVec2 min, ImVec2 max, float leftCheek, float rightCheek)
{
    dl->AddRectFilledMultiColor(min, max, kPanelTop, kPanelTop, kPanelBottom, kPanelBottom);
    dl->AddLine(ImVec2(min.x, min.y + 0.5f), ImVec2(max.x, min.y + 0.5f), IM_COL32(255, 255, 255, 26));
    cheek(dl, min, ImVec2(min.x + leftCheek, max.y));
    cheek(dl, ImVec2(max.x - rightCheek, min.y), max);
    // The shadow each cheek throws on the panel.
    const float sh = em(0.35f);
    dl->AddRectFilledMultiColor(ImVec2(min.x + leftCheek, min.y), ImVec2(min.x + leftCheek + sh, max.y),
                                IM_COL32(0, 0, 0, 90), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0),
                                IM_COL32(0, 0, 0, 90));
    dl->AddRectFilledMultiColor(ImVec2(max.x - rightCheek - sh, min.y), ImVec2(max.x - rightCheek, max.y),
                                IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 90), IM_COL32(0, 0, 0, 90),
                                IM_COL32(0, 0, 0, 0));
}

void brandStrip(const char* name, const char* tagline, float width)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = em(1.45f);
    ImGui::Dummy(ImVec2(width, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float nameScale = 1.12f;
    const float nameW = scaledTextWidth(nameScale, name);
    const float nameY = p.y + (h - em(nameScale)) * 0.5f;
    scaledText(dl, ImVec2(p.x + em(0.2f), nameY), nameScale, kSilk, name);
    scaledText(dl, ImVec2(p.x + em(0.2f) + 0.7f, nameY), nameScale, kSilk, name);      // a heavier stroke
    float x0 = p.x + em(0.2f) + nameW + em(0.8f), x1 = p.x + width - em(0.2f);
    const float tagW = silkSize(tagline).x;
    if (x1 - x0 > tagW + em(4.0f)) {
        silkText(dl, x1 - tagW * 0.5f, p.y + (h + silkSize(tagline).y) * 0.5f, kSilkDim, tagline);
        x1 -= tagW + em(0.8f);
    }
    if (x1 - x0 < em(1.0f)) return;
    // The stripe: three bands, warm to hot.
    static const ImU32 kBands[3] = { IM_COL32(240, 178, 60, 255), IM_COL32(232, 112, 44, 255),
                                     IM_COL32(196, 52, 44, 255) };
    const float band = std::max(2.0f, std::floor(em(0.17f))), pitch = band + std::max(1.0f, std::floor(em(0.1f)));
    const float y0 = std::floor(p.y + (h - (pitch * 2.0f + band)) * 0.5f);
    for (int i = 0; i < 3; ++i)
        dl->AddRectFilled(ImVec2(x0, y0 + pitch * static_cast<float>(i)),
                          ImVec2(x1, y0 + pitch * static_cast<float>(i) + band), kBands[i]);
}

float sectionChromeHeight() { return em(1.32f + 0.28f); }
float sectionPadX() { return em(0.5f); }

bool beginSection(const char* id, const char* title, ImVec2 size, ImU32 rule, ImVec2* origin, ImVec2* inner)
{
    const bool visible = ImGui::BeginChild(id, size, ImGuiChildFlags_NavFlattened,
                                           ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                               ImGuiWindowFlags_NoBackground);
    const ImVec2 p = ImGui::GetWindowPos();
    *origin = ImVec2(p.x + sectionPadX(), p.y + em(1.32f));
    *inner = ImVec2(size.x - sectionPadX() * 2.0f, size.y - sectionChromeHeight());
    if (!visible) return false;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + size.x, p.y + size.y);
    const float r = em(0.22f);
    dl->AddRectFilled(p, q, IM_COL32(255, 255, 255, 9), r);
    dl->AddRect(p, q, IM_COL32(0, 0, 0, 130), r);
    dl->AddLine(ImVec2(p.x + r, p.y + 1.5f), ImVec2(q.x - r, p.y + 1.5f), IM_COL32(255, 255, 255, 22));
    scaledText(dl, ImVec2(p.x + sectionPadX(), p.y + em(0.17f)), kSilkScale, kSilk, title);
    const float ruleY = std::floor(p.y + em(1.02f));
    dl->AddRectFilled(ImVec2(p.x + sectionPadX(), ruleY),
                      ImVec2(q.x - sectionPadX(), ruleY + std::max(1.0f, std::floor(em(0.11f)))), rule);
    return true;
}

void endSection() { ImGui::EndChild(); }

void displayFrame(ImDrawList* dl, ImVec2 min, ImVec2 max, bool smoked)
{
    const float r = em(0.18f);
    dl->AddRectFilled(min, max, smoked ? IM_COL32(12, 12, 14, 255) : IM_COL32(5, 20, 18, 255), r);
    // Glass: a faint reflection along the top, a dark inner edge.
    dl->AddRectFilledMultiColor(ImVec2(min.x + r, min.y + 1.0f), ImVec2(max.x - r, min.y + em(0.5f)),
                                IM_COL32(255, 255, 255, 16), IM_COL32(255, 255, 255, 16),
                                IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 0));
    dl->AddRect(min, max, IM_COL32(0, 0, 0, 255), r);
    dl->AddLine(ImVec2(min.x + r, max.y + 0.5f), ImVec2(max.x - r, max.y + 0.5f), IM_COL32(255, 255, 255, 30));
}

// ── controls ───────────────────────────────────────────────────────────

namespace {

void drawGlyph(ImDrawList* dl, ImVec2 c, float s, Glyph g, ImU32 col)
{
    switch (g) {
    case Glyph::Play:
        dl->AddTriangleFilled(ImVec2(c.x - s * 0.7f, c.y - s), ImVec2(c.x - s * 0.7f, c.y + s),
                              ImVec2(c.x + s, c.y), col);
        break;
    case Glyph::Pause:
        dl->AddRectFilled(ImVec2(c.x - s * 0.8f, c.y - s), ImVec2(c.x - s * 0.2f, c.y + s), col);
        dl->AddRectFilled(ImVec2(c.x + s * 0.2f, c.y - s), ImVec2(c.x + s * 0.8f, c.y + s), col);
        break;
    case Glyph::Stop:
        dl->AddRectFilled(ImVec2(c.x - s * 0.85f, c.y - s * 0.85f), ImVec2(c.x + s * 0.85f, c.y + s * 0.85f), col);
        break;
    case Glyph::Load:                                       // the "eject" mark
        dl->AddTriangleFilled(ImVec2(c.x - s, c.y + s * 0.2f), ImVec2(c.x + s, c.y + s * 0.2f),
                              ImVec2(c.x, c.y - s), col);
        dl->AddRectFilled(ImVec2(c.x - s, c.y + s * 0.5f), ImVec2(c.x + s, c.y + s), col);
        break;
    case Glyph::Up:
        dl->AddTriangleFilled(ImVec2(c.x - s, c.y + s * 0.7f), ImVec2(c.x + s, c.y + s * 0.7f),
                              ImVec2(c.x, c.y - s * 0.8f), col);
        break;
    case Glyph::Down:
        dl->AddTriangleFilled(ImVec2(c.x + s, c.y - s * 0.7f), ImVec2(c.x - s, c.y - s * 0.7f),
                              ImVec2(c.x, c.y + s * 0.8f), col);
        break;
    case Glyph::None:
        break;
    }
}

}  // namespace

float ledButtonWidth(const char* caption) { return std::max(em(kCapWidth), silkSize(caption).x + em(0.1f)); }
float ledButtonHeight() { return silkPx() * 2.0f + em(0.15f + kCapHeight); }

bool ledButton(const char* id, const char* caption, ImVec2 pos, float columnWidth, bool lit, ImU32 capColour,
               ImU32 ledColour, Glyph glyph, bool disabled)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float capW = std::min(columnWidth, em(kCapWidth)), capH = em(kCapHeight);
    const float capY = pos.y + ledButtonHeight() - capH;
    const ImVec2 c0(std::floor(pos.x + (columnWidth - capW) * 0.5f), std::floor(capY));
    if (caption[0]) silkText(dl, pos.x + columnWidth * 0.5f, capY - em(0.15f), disabled ? kSilkDim : kSilk, caption);

    ImGui::SetCursorScreenPos(c0);
    ImGui::BeginDisabled(disabled);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(capW, capH));
    ImGui::EndDisabled();
    const bool hovered = !disabled && ImGui::IsItemHovered();
    const bool held = !disabled && ImGui::IsItemActive();

    const float r = em(0.14f), sink = held ? std::max(1.0f, em(0.07f)) : 0.0f;
    const ImVec2 a(c0.x, c0.y + sink), b(c0.x + capW, c0.y + capH + sink);
    ImU32 body = capColour;
    if (disabled) body = blend(body, kPanelBottom, 0.62f);
    else if (held) body = shade(body, 0.84f);
    else if (hovered) body = shade(body, 1.1f);
    // The well the cap sits in, then the cap: a lit top edge, a shaded foot.
    dl->AddRectFilled(ImVec2(c0.x - 1.0f, c0.y - 1.0f), ImVec2(c0.x + capW + 1.0f, c0.y + capH + em(0.14f)),
                      IM_COL32(0, 0, 0, 170), r);
    dl->AddRectFilled(a, b, body, r);
    dl->AddRectFilled(ImVec2(a.x, b.y - em(0.26f)), b, shade(body, 0.8f), r, ImDrawFlags_RoundCornersBottom);
    dl->AddLine(ImVec2(a.x + r, a.y + 1.0f), ImVec2(b.x - r, a.y + 1.0f), blend(body, IM_COL32_WHITE, 0.45f));
    const float cx = (a.x + b.x) * 0.5f;
    float glyphY = (a.y + b.y) * 0.5f - em(0.08f);
    if (ledColour) {
        const ImVec2 l0(std::floor(cx - em(0.42f)), std::floor(a.y + em(0.24f)));
        const ImVec2 l1(l0.x + std::floor(em(0.84f)), l0.y + std::max(2.0f, std::floor(em(0.24f))));
        dl->AddRectFilled(ImVec2(l0.x - 1.0f, l0.y - 1.0f), ImVec2(l1.x + 1.0f, l1.y + 1.0f), IM_COL32(18, 18, 20, 255));
        if (lit && !disabled) {
            dl->AddRectFilled(ImVec2(l0.x - em(0.14f), l0.y - em(0.14f)), ImVec2(l1.x + em(0.14f), l1.y + em(0.14f)),
                              (ledColour & ~IM_COL32_A_MASK) | (ImU32{70} << IM_COL32_A_SHIFT), em(0.14f));
            dl->AddRectFilled(l0, l1, ledColour);
            dl->AddLine(ImVec2(l0.x + 1.0f, l0.y + 0.5f), ImVec2(l1.x - 1.0f, l0.y + 0.5f), IM_COL32(255, 255, 255, 150));
        } else {
            dl->AddRectFilled(l0, l1, shade(ledColour, 0.24f));
        }
        glyphY = a.y + capH * 0.66f;
    }
    drawGlyph(dl, ImVec2(cx, glyphY), em(0.27f), glyph, disabled ? blend(kInk, body, 0.6f) : kInk);
    if (!disabled && ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)
        dl->AddRect(ImVec2(a.x - 2.0f, a.y - 2.0f), ImVec2(b.x + 2.0f, b.y + 2.0f), kAccent, r, 1.5f);
    return pressed;
}

float knobWidth() { return em(3.3f); }
float knobHeight() { return em(3.75f); }

bool knob(const char* id, const char* caption, ImVec2 pos, float columnWidth, int* value, int lo, int hi, int reset,
          float curve, const char* valueText, bool disabled, const char* tooltip)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const float R = em(kKnobRadius), box = R + em(0.3f);
    const ImVec2 c(std::floor(pos.x + columnWidth * 0.5f), std::floor(pos.y + em(0.86f) + box));
    silkText(dl, c.x, pos.y + em(0.82f), disabled ? kSilkDim : kSilk, caption);

    const float span = static_cast<float>(std::max(1, hi - lo));
    const auto toT = [&](int v) { return std::pow(static_cast<float>(v - lo) / span, 1.0f / curve); };
    const auto fromT = [&](float t) {
        return lo + static_cast<int>(std::lround(span * std::pow(std::clamp(t, 0.0f, 1.0f), curve)));
    };
    int v = std::clamp(*value, lo, hi);
    const int step = curve > 1.0f ? std::max(1, (v - lo) / 24) : 1;

    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(ImVec2(c.x - box, c.y - box));
    ImGui::BeginDisabled(disabled);
    ImGui::InvisibleButton("knob", ImVec2(box * 2.0f, box * 2.0f));
    ImGui::EndDisabled();
    const bool hovered = !disabled && ImGui::IsItemHovered();
    const bool active = !disabled && ImGui::IsItemActive();
    const bool focused = !disabled && ImGui::IsItemFocused();
    // The wheel belongs to the knob only while it is HELD: hovering is not
    // enough, or wheeling the panel past a knob would turn it.
    const bool wheelOwned = active && ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    if (tooltip && !active && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s\nDrag up or right (Shift = fine). Double-click = default.\n"
                          "Right-click = type a value. Held, the wheel steps it.",
                          tooltip);

    ImGuiStorage* store = ImGui::GetStateStorage();
    const ImGuiID t0Id = ImGui::GetID("t0");
    if (!disabled) {
        if (ImGui::IsItemActivated()) store->SetFloat(t0Id, toT(v));
        if ((ImGui::IsItemClicked(ImGuiMouseButton_Left) && io.KeyCtrl) || ImGui::IsItemClicked(ImGuiMouseButton_Right))
            ImGui::OpenPopup("exact");
        else if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            v = std::clamp(reset, lo, hi);
            store->SetFloat(t0Id, toT(v));
        } else if (active) {
            const ImVec2 d = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f);
            if (d.x != 0.0f || d.y != 0.0f)
                v = fromT(store->GetFloat(t0Id, toT(v)) + (d.x - d.y) / (em(10.0f) * (io.KeyShift ? 8.0f : 1.0f)));
        }
        if (wheelOwned && io.MouseWheel != 0.0f) {
            v = std::clamp(v + (io.MouseWheel > 0.0f ? step : -step), lo, hi);
            store->SetFloat(t0Id, toT(v));                  // the drag goes on from here
            ImGui::ResetMouseDragDelta(ImGuiMouseButton_Left);
        }
        // The keypad's + and - only: on a PC AZERTY keyboard the main row's
        // '-' is the 6 key, which plays a note.
        if (focused && !active) {
            if (ImGui::IsKeyPressed(ImGuiKey_KeypadAdd)) v = std::min(hi, v + step);
            if (ImGui::IsKeyPressed(ImGuiKey_KeypadSubtract)) v = std::max(lo, v - step);
        }
    }
    // The typed value: applied as it is typed (so a click elsewhere keeps
    // it), + and - step it as often as they are clicked, Enter closes,
    // Escape gives back the value the popup opened on.
    const ImGuiID beforeId = ImGui::GetID("before");
    if (ImGui::BeginPopup("exact")) {
        if (ImGui::IsWindowAppearing()) {
            store->SetInt(beforeId, v);
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::TextUnformatted(caption);
        ImGui::SetNextItemWidth(em(8.0f));
        ImGui::PushItemFlag(ImGuiItemFlags_LiveEditOnInputScalar, true);
        ImGui::InputInt("##v", &v, 1, 10);
        ImGui::PopItemFlag();
        v = std::clamp(v, lo, hi);
        ImGui::TextDisabled("%d - %d   Enter = keep, Esc = cancel", lo, hi);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            v = std::clamp(store->GetInt(beforeId, v), lo, hi);
            ImGui::CloseCurrentPopup();
        } else if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();

    // Ticks, then the knob: a skirt, a cap, a pointer.
    const float dim = disabled ? 0.5f : 1.0f;
    const float a0 = kPi * 0.75f, sweep = kPi * 1.5f;
    for (int i = 0; i <= 10; ++i) {
        const float a = a0 + sweep * static_cast<float>(i) / 10.0f;
        const float r0 = R + em(0.12f), r1 = R + em(i % 5 == 0 ? 0.3f : 0.22f);
        dl->AddLine(ImVec2(c.x + std::cos(a) * r0, c.y + std::sin(a) * r0),
                    ImVec2(c.x + std::cos(a) * r1, c.y + std::sin(a) * r1), shade(kSilkDim, dim), 1.0f);
    }
    dl->AddCircleFilled(ImVec2(c.x + em(0.06f), c.y + em(0.12f)), R, IM_COL32(0, 0, 0, 110), 32);
    dl->AddCircleFilled(c, R, shade(IM_COL32(34, 35, 39, 255), dim), 32);
    dl->AddCircle(c, R, hovered || active ? kAccent : IM_COL32(8, 8, 10, 255), 32, hovered || active ? 1.5f : 1.0f);
    dl->AddCircleFilled(c, R * 0.74f, shade(IM_COL32(74, 77, 84, 255), dim), 32);
    dl->PathArcTo(c, R * 0.70f, kPi * 1.05f, kPi * 1.6f, 12);
    dl->PathStroke(IM_COL32(255, 255, 255, disabled ? 22 : 60), 1.0f);
    const float a = a0 + sweep * toT(v);
    dl->AddLine(ImVec2(c.x + std::cos(a) * R * 0.25f, c.y + std::sin(a) * R * 0.25f),
                ImVec2(c.x + std::cos(a) * R * 0.95f, c.y + std::sin(a) * R * 0.95f),
                disabled ? kSilkDim : (active ? kLedAmber : IM_COL32_WHITE), std::max(1.5f, em(0.13f)));
    if (focused && io.NavVisible) dl->AddCircle(c, box, kAccent, 32, 1.5f);
    if (valueText) silkText(dl, c.x, pos.y + knobHeight(), disabled ? kSilkDim : kVfdAmber, valueText);

    if (v == *value) return false;
    *value = v;
    return true;
}

// ── indicators ─────────────────────────────────────────────────────────

namespace {

float segAdvance(char ch, float h) { return ch == ':' || ch == '.' ? h * 0.3f : h * 0.78f; }

}  // namespace

float sevenSegWidth(const char* text, float height)
{
    float w = 0.0f;
    for (const char* p = text; *p; ++p) w += segAdvance(*p, height);
    return w;
}

void sevenSeg(ImDrawList* dl, ImVec2 pos, float height, const char* text, ImU32 on, ImU32 ghost)
{
    // Segments a..g as bits 0..6.
    static const unsigned char kDigits[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };
    const float h = height, w = h * 0.54f, th = std::max(1.5f, h * 0.105f), slant = h * 0.08f;
    const auto pt = [&](float x, float fx, float fy) {       // fx, fy in 0..1 of the digit box
        return ImVec2(x + slant * (1.0f - fy) + fx * w, pos.y + fy * h);
    };
    float x = pos.x;
    for (const char* p = text; *p; ++p) {
        const char ch = *p;
        if (ch == ':' || ch == '.') {
            const float cx = x + h * 0.1f;
            if (ch == ':') dl->AddCircleFilled(ImVec2(cx + slant * 0.7f, pos.y + h * 0.3f), th * 0.6f, on, 8);
            dl->AddCircleFilled(ImVec2(cx + (ch == ':' ? slant * 0.3f : 0.0f), pos.y + (ch == ':' ? h * 0.7f : h - th * 0.5f)),
                                th * 0.6f, on, 8);
            x += segAdvance(ch, h);
            continue;
        }
        const unsigned mask = ch >= '0' && ch <= '9' ? kDigits[ch - '0'] : (ch == '-' ? 0x40u : 0u);
        const float g = th * 0.75f / w, e = th * 0.5f / h;   // gaps at the corners, half a stroke
        const ImVec2 seg[7][2] = {
            { pt(x, g, e), pt(x, 1.0f - g, e) },                           // a
            { pt(x, 1.0f, e * 2.0f), pt(x, 1.0f, 0.5f - e) },              // b
            { pt(x, 1.0f, 0.5f + e), pt(x, 1.0f, 1.0f - e * 2.0f) },       // c
            { pt(x, g, 1.0f - e), pt(x, 1.0f - g, 1.0f - e) },             // d
            { pt(x, 0.0f, 0.5f + e), pt(x, 0.0f, 1.0f - e * 2.0f) },       // e
            { pt(x, 0.0f, e * 2.0f), pt(x, 0.0f, 0.5f - e) },              // f
            { pt(x, g, 0.5f), pt(x, 1.0f - g, 0.5f) },                     // g
        };
        for (int s = 0; s < 7; ++s) dl->AddLine(seg[s][0], seg[s][1], (mask >> s) & 1 ? on : ghost, th);
        x += segAdvance(ch, h);
    }
}

void ledBar(ImDrawList* dl, ImVec2 min, ImVec2 size, int lit, int total, ImU32 colour, float brightness)
{
    if (total <= 0 || size.x < static_cast<float>(total) * 2.0f) return;
    const float pitch = size.x / static_cast<float>(total);
    const float gap = pitch >= 4.0f ? 1.0f : 0.0f;
    const ImU32 on = shade(colour, brightness), off = shade(colour, 0.16f);
    for (int i = 0; i < total; ++i) {
        const float x0 = std::floor(min.x + pitch * static_cast<float>(i));
        const float x1 = std::max(x0 + 1.0f, std::floor(min.x + pitch * static_cast<float>(i + 1)) - gap);
        dl->AddRectFilled(ImVec2(x0, min.y), ImVec2(x1, min.y + size.y), i < lit ? on : off);
    }
}

// [B] GI AY-3-8910 data sheet, envelope shape / cycle control (R13): bit 3
// CONTINUE, bit 2 ATTACK, bit 1 ALTERNATE, bit 0 HOLD. Without CONTINUE the
// envelope runs one period and stays at zero.
void envelopeShape(ImDrawList* dl, ImVec2 min, ImVec2 size, int shape, ImU32 colour, float thickness)
{
    const bool cont = shape & 8, attack = shape & 4, alt = shape & 2, hold = shape & 1;
    const float seg = size.x / 4.0f;
    const auto at = [&](float x, bool high) { return ImVec2(x, high ? min.y : min.y + size.y); };
    ImVec2 pts[8];
    int n = 0;
    bool level = attack;                    // where the first period ends
    bool up = attack;                       // the direction of the period just drawn
    pts[n++] = at(min.x, !attack);
    pts[n++] = at(min.x + seg, level);
    for (int p = 1; p < 4; ++p) {
        const float x0 = min.x + seg * static_cast<float>(p), x1 = x0 + seg;
        if (!cont || hold) {
            const bool rest = cont && attack != alt;
            if (level != rest) pts[n++] = at(x0, rest);
            level = rest;
            pts[n++] = at(min.x + size.x, rest);
            break;
        }
        if (alt) up = !up;
        else     pts[n++] = at(x0, !up);    // the saw jumps back
        level = up;
        pts[n++] = at(x1, level);
    }
    dl->AddPolyline(pts, n, colour, thickness);
}

// ── the keyboard ───────────────────────────────────────────────────────

void whiteKey(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 tint, bool down)
{
    const float r = std::min(em(0.16f), (p1.x - p0.x) * 0.25f);
    ImU32 face = IM_COL32(242, 241, 234, 255);
    if (tint) face = blend(face, tint, 0.7f);
    if (down) face = shade(face, 0.9f);
    dl->AddRectFilled(p0, p1, face, r, ImDrawFlags_RoundCornersBottom);
    // The front lip (shorter when the key is down), a lit left edge, a
    // shaded right one.
    const float lip = em(down ? 0.12f : 0.3f);
    dl->AddRectFilled(ImVec2(p0.x, p1.y - lip), p1, shade(face, 0.8f), r, ImDrawFlags_RoundCornersBottom);
    dl->AddLine(ImVec2(p0.x + 1.5f, p0.y), ImVec2(p0.x + 1.5f, p1.y - lip), IM_COL32(255, 255, 255, 140));
    dl->AddLine(ImVec2(p1.x - 1.5f, p0.y), ImVec2(p1.x - 1.5f, p1.y - lip), IM_COL32(0, 0, 0, 30));
    dl->AddRect(p0, p1, IM_COL32(28, 28, 30, 255), r, 1.0f, ImDrawFlags_RoundCornersBottom);
}

void blackKey(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 tint, bool down)
{
    const float w = p1.x - p0.x, r = std::min(em(0.12f), w * 0.2f);
    const float front = em(down ? 0.16f : 0.42f), side = std::max(1.0f, w * 0.12f);
    // Its shadow on the white keys, the body, then the raised top face.
    dl->AddRectFilled(ImVec2(p0.x + side, p0.y), ImVec2(p1.x + em(down ? 0.1f : 0.22f), p1.y + em(0.06f)),
                      IM_COL32(0, 0, 0, 70), r, ImDrawFlags_RoundCornersBottom);
    dl->AddRectFilled(p0, p1, IM_COL32(14, 14, 16, 255), r, ImDrawFlags_RoundCornersBottom);
    ImU32 top = IM_COL32(52, 53, 58, 255), foot = IM_COL32(30, 30, 34, 255);
    if (tint) { top = tint; foot = shade(tint, 0.7f); }
    const ImVec2 f0(p0.x + side, p0.y), f1(p1.x - side, p1.y - front);
    dl->AddRectFilledMultiColor(f0, f1, foot, foot, top, top);
    dl->AddLine(ImVec2(f0.x, f1.y), ImVec2(f1.x, f1.y), blend(top, IM_COL32_WHITE, 0.35f));
    dl->AddLine(ImVec2(f0.x + 0.5f, f0.y), ImVec2(f0.x + 0.5f, f1.y), IM_COL32(255, 255, 255, 36));
}

void keyBed(ImDrawList* dl, ImVec2 min, ImVec2 max, float felt)
{
    dl->AddRectFilled(ImVec2(min.x, min.y - felt), ImVec2(max.x, min.y), IM_COL32(120, 22, 26, 255));
    dl->AddLine(ImVec2(min.x, min.y - felt + 0.5f), ImVec2(max.x, min.y - felt + 0.5f), IM_COL32(0, 0, 0, 200));
    const float sh = std::min(em(0.7f), (max.y - min.y) * 0.3f);
    dl->AddRectFilledMultiColor(min, ImVec2(max.x, min.y + sh), IM_COL32(0, 0, 0, 120), IM_COL32(0, 0, 0, 120),
                                IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0));
}

}  // namespace aykeys::panel
