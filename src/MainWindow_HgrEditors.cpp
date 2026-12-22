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
#include "Utf8Path.h"
#include "hgrpaint/FontLibrary.h"
#include "hgrpaint/HgrPaintEditor.h"
#include "hgrsprite/HgrSpriteEditor.h"
#include "imgui.h"

#include <GLFW/glfw3.h>
#include <string>
#include <utility>

void MainWindow::renderHgrPaintWindow()
{
    if (!show(pom2::PanelId::HgrPaint)) return;

    const float w = hgrpaint::kHiresWidth  * 3.0f + 40.0f;
    const float h = hgrpaint::kHiresHeight * 3.0f + 180.0f;
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_FirstUseEver);
    if (hgrPaintEditor->takeFocusRequest()) {
        ImGui::SetNextWindowFocus();
        ImGui::SetNextWindowCollapsed(false);
    }
    // Not drawn this frame (a tab behind another, collapsed) or closed by
    // its X: "Keep this page on screen" lets go now, and the program's
    // display comes back (PaintDisplayHold.h). A panel closed from a menu or
    // the palette lets go on that frame too (MainWindow_Panels.cpp).
    bool drawn = false;
    if (ImGui::Begin("Paint Editor###HGR Paint Editor", &show(pom2::PanelId::HgrPaint))) {
        editorMemory_.capture(*controller);
        hgrPaintEditor->render(editorMemory_.main(), editorMemory_.aux());
        drawn = true;
    }
    ImGui::End();
    if (!drawn || !show(pom2::PanelId::HgrPaint)) hgrPaintEditor->noteWindowHidden();
    hgrpaint::PaintClip selection;
    bool secondPage = false;
    if (hgrPaintEditor->takeSpriteSelection(selection, secondPage)) {
        hgrSpriteEditor->editSelection(selection, secondPage);
        show(pom2::PanelId::HgrSprite) = true;
    }
}

// A font dropped on POM2's window (onFileDrop, MainWindow_FileInput.cpp). A
// .ttf/.ttc/.otf/.bdf is a font wherever it lands: the Paint editor opens on
// its Text tool with it (it used to be refused as "neither a disk image nor
// a known ROM dump"). A picture is a sheet of characters only when dropped
// ON the Paint editor showing its Text tool; anywhere else it falls through
// to the routes it always took. Runs inside glfwPollEvents, between two
// frames: the editor is told, not drawn (offerFontFile calls no ImGui).
bool MainWindow::routePaintFontDrop(int count, const char** paths, bool atPointer)
{
    if (!hgrPaintEditor) return false;
    const auto offer = [&](const char* path) {
        show(pom2::PanelId::HgrPaint) = true;
        const std::string name = pom2::utf8(pom2::fsPath(path).filename());
        tapeStatusMessage = hgrPaintEditor->offerFontFile(path)
            ? "Paint editor font: " + name
            : "Font not loaded: " + name + " (the Paint editor says why)";
        tapeStatusUntil = lastFrameTime + 4.0;
    };
    for (int i = 0; i < count; ++i)
        if (paths[i] && hgrpaint::isFontFileName(paths[i])) { offer(paths[i]); return true; }
    double x = 0, y = 0;
    if (atPointer && window) glfwGetCursorPos(window, &x, &y);
    if (!hgrPaintEditor->takesFontPictureDrop(atPointer && window, static_cast<float>(x),
                                              static_cast<float>(y)))
        return false;
    for (int i = 0; i < count; ++i)
        if (paths[i] && hgrpaint::isFontPictureName(paths[i])) { offer(paths[i]); return true; }
    return false;
}

void MainWindow::renderHgrSpriteWindow()
{
    if (!show(pom2::PanelId::HgrSprite)) return;
    ImGui::SetNextWindowSize(ImVec2(760, 560), ImGuiCond_FirstUseEver);
    if (hgrSpriteEditor->takeFocusRequest()) {
        ImGui::SetNextWindowFocus();
        ImGui::SetNextWindowCollapsed(false);
    }
    if (ImGui::Begin("HGR Sprite Editor", &show(pom2::PanelId::HgrSprite))) {
        editorMemory_.capture(*controller);
        hgrSpriteEditor->render(editorMemory_.main(), editorMemory_.aux());
    }
    ImGui::End();
    hgrpaint::PaintClip sprite;
    bool secondPage = false;
    if (hgrSpriteEditor->takePaintStamp(sprite, secondPage)) {
        hgrPaintEditor->pasteSprite(std::move(sprite), secondPage);
        show(pom2::PanelId::HgrPaint) = true;
    }
}
