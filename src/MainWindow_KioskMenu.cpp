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

#include "MainWindow.h"
#include "IconsFontAwesome6.h"
#include "Utf8Path.h"
#include "kiosk/KioskNavigation.h"
#include "imgui.h"

#include <cstdarg>
#include <cstdio>

void MainWindow::renderKioskMenu()
{
    if (!kioskMenuOpen_) return;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 disp = vp->Size;
    const bool keysPage = (kioskPage_ == KioskPage::Keys);

    const ImVec4 kYellow(1.0f, 0.85f, 0.30f, 1.0f);
    const ImVec4 kGreen (0.47f, 0.90f, 0.47f, 1.0f);
    const ImVec4 kDim   (0.50f, 0.50f, 0.50f, 1.0f);
    const ImVec4 kGrey  (0.60f, 0.60f, 0.60f, 1.0f);

    // Full-screen dim veil behind every page EXCEPT the keyboard band (there
    // the game must stay visible so you see keys land).
    if (!keysPage) {
        ImGui::SetNextWindowPos(vp->Pos);
        ImGui::SetNextWindowSize(disp);
        ImGui::SetNextWindowBgAlpha(0.85f);
        ImGui::Begin("##kioskVeil", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
        ImGui::End();
    }

    // Geometry: centered panel for full-screen pages, bottom band for keys.
    if (keysPage) {
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + disp.x * 0.5f, vp->Pos.y + disp.y * 0.98f),
                                ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::SetNextWindowSize(ImVec2(disp.x * 0.66f, disp.y * 0.34f), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.72f);
    } else {
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + disp.x * 0.5f, vp->Pos.y + disp.y * 0.5f),
                                ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(disp.x * 0.82f, disp.y * 0.80f), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(12, 12, 18, 245));
    }
    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(220, 200, 80, 255));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f);
    // The kiosk screen is a full-viewport OPAQUE window — force the menu to
    // the front every frame or it renders hidden behind the black background.
    ImGui::SetNextWindowFocus();
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoNavInputs;

    ImGui::Begin("##kioskMenu", nullptr, flags);

    auto rowText = [&](bool sel, const ImVec4& col, const char* fmt, ...) {
        va_list ap; va_start(ap, fmt);
        char buf[512]; std::vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
        if (sel) ImGui::PushStyleColor(ImGuiCol_Text, col);
        ImGui::TextWrapped("%s %s", sel ? "\xe2\x96\xb6" : "  ", buf);
        if (sel) { ImGui::PopStyleColor(); ImGui::SetScrollHereY(0.5f); }
    };

    // ================= LIST — two zones (games / actions) ================
    if (kioskPage_ == KioskPage::List) {
        const int nd = int(kioskDiskLabels_.size());
        const bool zGames = (kioskZone_ == KioskZone::Games);

        ImGui::SetWindowFontScale(3.0f);
        ImGui::TextColored(kYellow, ICON_FA_GAMEPAD " MENU");
        ImGui::SetWindowFontScale(1.4f);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(kGrey, "\xe2\x97\x80\xe2\x96\xb6 switch zone   \xc2\xb7   "
                                  "up/down select   \xc2\xb7   L1/R1 fast   \xc2\xb7   "
                                  "A confirm   \xc2\xb7   B resume   \xc2\xb7   Shift+F2 / SELECT keyboard");
        ImGui::TextColored(kGrey, "During play: F3 pause · F4 speed · hold F6 rewind");
        ImGui::TextColored(kGrey, "F9 capture · F10 windowed · F11 / F12 reset during play");
        ImGui::PopTextWrapPos();
        ImGui::Separator();

        // Footer reserve = the 4 action rows @2.3 + a "disks found" line @1.3.
        const float sp = ImGui::GetStyle().ItemSpacing.y;
        const float bf = ImGui::GetFontSize();
        // 5.0f = the five action rows @2.3 (Restart / Keyboard / ROM
        // folders / Exit kiosk / Quit). Reserving four clipped the last
        // one below the panel edge — the window is NoScrollbar and a
        // gamepad user cannot scroll to it.
        const float footer = 5.0f * (bf * 2.3f + sp) + (bf * 1.3f + sp) + (sp + 6.0f);

        ImGui::SetWindowFontScale(1.6f);
        ImGui::TextColored(zGames ? kYellow : kDim,
                           zGames ? "\xe2\x96\xb6 " ICON_FA_COMPACT_DISC " GAMES"
                                  : "  " ICON_FA_COMPACT_DISC " GAMES");
        ImGui::BeginChild("##kdList", ImVec2(0, ImGui::GetContentRegionAvail().y - footer), true);
        ImGui::SetWindowFontScale(2.6f);
        if (nd == 0)
            ImGui::TextColored(kDim, "(no disks — add a ROM folder)");
        for (int i = 0; i < nd; ++i) {
            const bool sel = (i == kioskDiskSel_);
            const ImVec4 col = zGames ? kGreen : kDim;
            // ● marks the disk currently in the boot drive (flip-disk anchor).
            const bool mounted = !kioskMountedPath_.empty() &&
                                 kioskDiskPaths_[i] == kioskMountedPath_;
            rowText(sel, col, "%s%s", mounted ? ICON_FA_COMPACT_DISC " " : "",
                    kioskDiskLabels_[i].c_str());
        }
        ImGui::EndChild();

        // Actions column.
        ImGui::SetWindowFontScale(2.3f);
        const bool zAct = (kioskZone_ == KioskZone::Actions);
        auto actionRow = [&](int idx, const ImVec4& col, const char* label) {
            const bool sel = (kioskActSel_ == idx);
            ImGui::PushStyleColor(ImGuiCol_Text, (sel && zAct) ? kGreen : (zAct ? col : kDim));
            ImGui::Text("%s %s", (sel && zAct) ? "\xe2\x96\xb6" : "  ", label);
            ImGui::PopStyleColor();
        };
        actionRow(0, ImVec4(1.0f, 0.60f, 0.15f, 1.0f), ICON_FA_ROTATE " RESTART MACHINE");
        actionRow(1, ImVec4(0.55f, 0.80f, 1.0f, 1.0f), ICON_FA_KEYBOARD " KEYBOARD");
        actionRow(2, ImVec4(0.60f, 0.95f, 0.60f, 1.0f), ICON_FA_FOLDER_OPEN " ROM FOLDERS");
        // Exit to the windowed GUI. Discoverable here because a kiosk user
        // has no menu bar and may not know about Ctrl+Alt+F / F10.
        actionRow(3, ImVec4(0.80f, 0.80f, 1.0f, 1.0f),
                  ICON_FA_COMPRESS " EXIT KIOSK (WINDOWED)");
        actionRow(4, ImVec4(1.0f, 0.50f, 0.40f, 1.0f), ICON_FA_RIGHT_FROM_BRACKET " QUIT");

        ImGui::SetWindowFontScale(1.3f);
        ImGui::Separator();
        ImGui::TextColored(kYellow, ICON_FA_COMPACT_DISC " Disks found: %d", nd);
        if (!kioskStatus_.empty()) ImGui::TextColored(kGrey, "%s", kioskStatus_.c_str());
        ImGui::SetWindowFontScale(1.0f);
    }

    // ================= KEYBOARD band (game runs underneath) ==============
    else if (kioskPage_ == KioskPage::Keys) {
        ImGui::SetWindowFontScale(1.5f);
        ImGui::TextColored(kYellow, ICON_FA_KEYBOARD " KEYBOARD");
        ImGui::SameLine();
        ImGui::TextColored(kGrey, "  A send  \xc2\xb7  B / Shift+F2 close  \xc2\xb7  F3 pause / resume");
        ImGui::Separator();
        for (int r = 0; r < pom2::kiosk::rowCount; ++r) {
            ImGui::SetWindowFontScale(2.2f);
            for (int i = pom2::kiosk::rowStart[r]; i < pom2::kiosk::rowStart[r + 1]; ++i) {
                const bool sel = (i == kioskKeySel_);
                if (i > pom2::kiosk::rowStart[r]) ImGui::SameLine();
                if (sel) ImGui::PushStyleColor(ImGuiCol_Text, kGreen);
                char cell[24];
                std::snprintf(cell, sizeof cell, sel ? "[%s]" : " %s ", pom2::kiosk::keys[i].label);
                ImGui::TextUnformatted(cell);
                if (sel) ImGui::PopStyleColor();
            }
            ImGui::Dummy(ImVec2(0, 4));
        }
        ImGui::SetWindowFontScale(1.0f);
    }

    // ================= QUIT confirmation =================================
    else if (kioskPage_ == KioskPage::Quit) {
        ImGui::SetWindowFontScale(3.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), ICON_FA_RIGHT_FROM_BRACKET " QUIT?");
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0, 30));
        ImGui::SetWindowFontScale(2.2f);
        ImGui::TextColored(kGreen, ICON_FA_POWER_OFF " (A) Yes, quit");
        ImGui::SetWindowFontScale(1.8f);
        ImGui::TextColored(kGrey, "(B) No, back to menu");
        ImGui::SetWindowFontScale(1.0f);
    }

    // ================= ROM folders manager ==============================
    else if (kioskPage_ == KioskPage::RomDirs) {
        ImGui::SetWindowFontScale(2.6f);
        ImGui::TextColored(kYellow, ICON_FA_FOLDER_OPEN " ROM FOLDERS");
        ImGui::SetWindowFontScale(1.4f);
        ImGui::TextColored(kGrey, "up/down move   \xc2\xb7   A add / remove   \xc2\xb7   B back");
        ImGui::Separator();
        ImGui::BeginChild("##kRomDirs", ImVec2(0, 0), true);
        ImGui::SetWindowFontScale(2.2f);
        const int total = 1 + int(kioskRomDirs_.size());
        for (int i = 0; i < total; ++i) {
            const bool sel = (i == kioskRomDirSel_);
            if (i == 0) {
                rowText(sel, kGreen, ICON_FA_PLUS " [ ADD A FOLDER ]");
            } else {
                if (sel) ImGui::PushStyleColor(ImGuiCol_Text, kGreen);
                ImGui::Text("%s " ICON_FA_XMARK " %s", sel ? "\xe2\x96\xb6" : "  ",
                            kioskRomDirs_[i - 1].c_str());
                if (sel) { ImGui::PopStyleColor(); ImGui::SetScrollHereY(0.5f); }
            }
        }
        if (kioskRomDirs_.empty()) {
            ImGui::SetWindowFontScale(1.3f);
            ImGui::TextColored(kDim, "   (only the booted disk's folder is scanned)");
        }
        ImGui::EndChild();
        ImGui::SetWindowFontScale(1.0f);
    }

    // ================= Directory browser ================================
    else if (kioskPage_ == KioskPage::Browse) {
        ImGui::SetWindowFontScale(2.4f);
        ImGui::TextColored(kYellow, ICON_FA_FOLDER_OPEN " SELECT ROM FOLDER");
        ImGui::SetWindowFontScale(1.4f);
        ImGui::TextColored(kGrey, "up/down move   \xc2\xb7   A enter / select   \xc2\xb7   B cancel");
        ImGui::Separator();
        ImGui::SetWindowFontScale(1.5f);
        ImGui::TextColored(ImVec4(0.7f, 0.85f, 1.0f, 1.0f), "%s", kioskBrowseDir_.c_str());
        ImGui::Separator();
        ImGui::BeginChild("##kBrowse", ImVec2(0, 0), true);
        ImGui::SetWindowFontScale(2.1f);
        const int nShort = int(kioskBrowseShortcutPaths_.size());
        const int total  = 2 + nShort + int(kioskBrowseSubdirs_.size());
        for (int i = 0; i < total; ++i) {
            const bool sel = (i == kioskBrowseSel_);
            if (i == 0)                 rowText(sel, kGreen, ICON_FA_STAR " [ USE THIS FOLDER ]");
            else if (i == 1)            rowText(sel, kGreen, ICON_FA_FOLDER_OPEN " ..");
            else if (i < 2 + nShort)    rowText(sel, kGreen, "%s", kioskBrowseShortcutLabels_[i - 2].c_str());
            else                        rowText(sel, kGreen, ICON_FA_FOLDER_OPEN " %s",
                                                pom2::utf8(pom2::fsPath(kioskBrowseSubdirs_[i - 2 - nShort]).filename()).c_str());
        }
        ImGui::EndChild();
        ImGui::SetWindowFontScale(1.0f);
    }

    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(keysPage ? 1 : 2);
}
