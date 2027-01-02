// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdio>
#include <string>
#include <array>

inline int hgrpaint::HgrPaintEditorTestAccess::stampCases()
{
    int count = 0, failures = 0;
    const auto check = [&](bool ok, const std::string& title) {
        std::printf("%03d %s %s\n", ++count, ok ? "PASS" : "FAIL", title.c_str());
        failures += !ok;
    };
    using std::to_string;
    PaintClip mask;
    mask.w = 7;
    mask.h = 2;
    mask.spritePalette = 1;
    for (int i = 0; i < 14; ++i)
        mask.px.push_back(i % 3 == 1 ? HgrColor::Black : HgrColor::White);

    // Independent dot oracle, including bit 7 and all untouched page bytes.
    for (bool page : {false, true})
    for (int blend = 0; blend < 5; ++blend)
    for (int x : {0, 6, 13, 277}) {
        E e(nullptr);
        e.pasteSprite(mask, page);
        e.spriteBlend_ = blend;
        const int y = x == 277 ? 191 : 7;
        std::fill(e.shadow.begin(), e.shadow.end(), 0x55);
        const auto initial = e.shadow;
        auto expected = initial;
        for (int dy = 0; dy < 2 && y + dy < 192; ++dy)
        for (int dx = 0; dx < 7 && x + dx < 280; ++dx) {
            const bool lit = (dy * 7 + dx) % 3 != 1;
            auto& byte = expected[hgrByteOffset(x + dx, y + dy)];
            const int bit = 1 << ((x + dx) % 7);
            const bool was = (byte & bit) != 0;
            const bool now = blend == 1 ? lit : blend == 3 ? was != lit :
                             blend == 4 ? was && lit : was || lit;
            if (lit && blend < 2) byte |= 128;
            if (now) byte |= bit;
            else byte &= ~bit;
        }
        e.pasteFloatingAt(x, y);
        bool ok = !e.pasting && e.page2 == page && e.shadow == expected &&
                  e.undo.size() == (initial != expected);
        e.doUndo();
        ok &= e.shadow == initial;
        e.doRedo();
        check(ok && e.shadow == expected, "HGR page " + to_string(page+1) +
              " blend " + to_string(blend) + " x " + to_string(x));
    }

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(800, 600);
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    unsigned char* pixels;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    const auto press = [&](E& e, ImGuiKey key) {
        for (bool down : {true, false}) {
            io.AddKeyEvent(key, down);
            ImGui::NewFrame();
            ImGui::SetNextWindowFocus();
            ImGui::Begin("stamp");
            e.handleShortcuts();
            ImGui::End();
            ImGui::Render();
        }
    };
    for (bool page : {false, true})
    for (int grid = 0; grid < 4; ++grid)
    for (auto key : {ImGuiKey_Enter, ImGuiKey_KeypadEnter}) {
        E e(nullptr);
        e.pasteSprite(mask, page);
        e.spriteGrid_ = grid;
        e.repeatSprite_ = true;
        press(e, ImGuiKey_RightArrow);
        const int x = std::array{1,2,7,14}[grid];
        press(e, key);
        const auto once = e.shadow;
        bool ok = e.pasting && e.pasteX == x && pixelOn(once.data(), x, 0);
        press(e, ImGuiKey_DownArrow);
        press(e, key);
        ok &= e.undo.size() == 2 && e.pasting;
        press(e, ImGuiKey_Escape);
        e.doUndo();
        check(ok && !e.pasting && e.shadow == once, "repeat HGR page " + to_string(page+1) +
              " step " + to_string(x) + (key == ImGuiKey_Enter ? " enter" : " keypad"));
    }

    for (bool page : {false, true})
    for (int turn = 0; turn < 4; ++turn)
    for (int x : {0, 1, 138}) {
        E e(nullptr);
        PaintClip sprite;
        sprite.sixteen = sprite.seeThrough = true;
        sprite.w = 3;
        sprite.h = 2;
        sprite.idx = {9, 0, 9, 9, 9, 9};
        for (int i = 0; i < turn; ++i) turnClipCW(sprite);
        e.pasteSprite(sprite, page);
        e.repeatSprite_ = true;
        e.pasteX = x;
        std::fill(e.shadow.begin(), e.shadow.end(), 0x55);
        const auto initial = e.shadow;
        auto expected = initial;
        const auto stamp = [&](int y) {
            for (int dy = 0; dy < sprite.h && y + dy < 192; ++dy)
            for (int dx = 0; dx < sprite.w && x + dx < 140; ++dx)
                if (sprite.idx[dy * sprite.w + dx])
                    plotDhgrPixel(expected.data(), x + dx, y + dy, 9);
        };
        stamp(0);
        press(e, ImGuiKey_Enter);
        const auto once = expected;
        bool ok = e.pasting && e.shadow == once && e.page2 == page && e.dhgrMode;
        e.pasteY = 191;
        stamp(191);
        press(e, ImGuiKey_KeypadEnter);
        ok &= e.pasting && e.shadow == expected && e.undo.size() == 2;
        e.doUndo();
        ok &= e.shadow == once;
        e.doUndo();
        check(ok && e.shadow == initial, "repeat DHGR page " + to_string(page+1) +
              " turn " + to_string(turn) + " x " + to_string(x));
    }

    for (int mode = 0; mode < 4; ++mode)
    for (int scenario = 0; scenario < 5; ++scenario) {
        E e(nullptr);
        e.switchPage(mode, false);
        e.hasSel = true;
        e.selX0 = 14; e.selY0 = 8; e.selX1 = 27; e.selY1 = 15;
        if (scenario == 1) { std::swap(e.selX0, e.selX1); std::swap(e.selY0, e.selY1); }
        e.copySelection(false);
        if (scenario == 2) press(e, ImGuiKey_Escape);
        if (scenario == 3) e.switchPage(mode, true);
        if (scenario == 4) { e.tool = E::Tool::Select; e.dragging = true; }
        const bool selected = e.hasSel;
        e.startPaste();
        const bool positioned = e.pasting && !e.dragging && e.pasteX == (selected ? 14 : 0) &&
                                e.pasteY == (selected ? 8 : 0);
        e.repeatSprite_ = true; // A previous sprite must not make an ordinary copy repeat.
        press(e, ImGuiKey_Enter);
        check(positioned && !e.pasting, "toolbar mode " + to_string(mode) +
              " " + std::array{"selection","reverse","escape","page","drag"}[scenario]);
    }
    ImGui::DestroyContext();
    return failures || count != 100;
}
