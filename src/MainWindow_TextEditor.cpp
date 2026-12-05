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

// MainWindow_TextEditor — Tools ▸ Text Editor in the window: its draw, the
// memory it reads, and the settings it keeps (`text_editor_*`). The editor
// is portable (textpaint/TextEditor.h) and draws through the Paint editor's
// host (Pom2HgrPaintHost: the scratch display, the machine's own glyphs, the
// catalogued character sets for the picture import).

#include "MainWindow.h"

#include "CharRomCatalog.h"
#include "EmulationController.h"
#include "Memory.h"
#include "PanelCatalog.h"
#include "Pom2HgrPaintHost.h"
#include "Settings.h"
#include "textpaint/TextEditor.h"
#include "imgui.h"

#include <memory>
#include <string>

void MainWindow::renderTextEditorWindow()
{
    bool& open = show(pom2::PanelId::TextEditor);
    // The open flag every frame, so the editor tells a TRUE open (closed ->
    // open: it then follows the page on screen) from a docked tab coming back.
    if (textEditor_) textEditor_->noteWindowOpen(open);
    if (!open) return;
    if (!textEditor_) {
        textEditor_ = std::make_unique<textpaint::TextEditor>(hgrPaintHost.get());
        textEditor_->noteWindowOpen(true);
    }

    // The catalog's title, the identity "###TextEditor" (the layouts dock it
    // by that name; renaming the window is one string in PanelCatalog.h).
    static const std::string title =
        std::string(pom2::panelInfo(pom2::PanelId::TextEditor).title) + "###TextEditor";
    ImGui::SetNextWindowSize(ImVec2(textpaint::kCols * textpaint::kCellW * 3.0f + 180.0f,
                                    textpaint::kRows * textpaint::kCellH * 3.0f + 150.0f),
                             ImGuiCond_FirstUseEver);
    if (ImGui::Begin(title.c_str(), &open)) {
        // What the machine's character generator is CALLED, for the import
        // dialog's "this page will look different" line: the toolbar's pick,
        // or the file the profile loaded. (Its national letters the editor
        // reads off the glyphs the machine draws, not from this name.)
        hgrPaintHost->setLiveDisplay(display.get());   // a card's picture on screen
        hgrPaintHost->setRunningCharSet(
            charRomLocale != pom2::CharRomLocale::ProfileDefault
                ? std::string(pom2::charRomEntry(charRomLocale).displayName) : std::string(),
            charRomPath);
        {   // Main RAM (+ the aux bank) under the lock, nothing else under it.
            auto st = controller->lockState();
            const Memory& mem = st.memory();
            hgrPaintMem_.assign(mem.data(), mem.data() + 0x10000);
            if (mem.isIIE())
                hgrPaintAux_.assign(mem.videoAuxData(), mem.videoAuxData() + 0x10000);
            else
                hgrPaintAux_.clear();
        }
        textEditor_->render(hgrPaintMem_, hgrPaintAux_.empty() ? nullptr : &hgrPaintAux_);
    }
    ImGui::End();
}

void MainWindow::restoreTextEditorSettings()
{
    if (!textEditor_) textEditor_ = std::make_unique<textpaint::TextEditor>(hgrPaintHost.get());
    textpaint::TextEditor::Session s;
    s.page2      = settings->getBool  ("text_editor_page2", false);
    s.col80      = settings->getBool  ("text_editor_col80", false);
    s.zoomIdx    = settings->getInt   ("text_editor_zoom",  2);
    s.fit        = settings->getBool  ("text_editor_fit",   true);
    s.attr       = settings->getInt   ("text_editor_attr",  0);
    s.current    = settings->getInt   ("text_editor_char",  0xAA);
    s.browserDir = settings->getString("text_editor_dir",   "");
    // restoreSession clamps: 80 columns only with an aux bank, an unknown
    // attribute is normal.
    textEditor_->restoreSession(s);
}

void MainWindow::saveTextEditorSettings()
{
    if (!textEditor_) return;   // never built: what was read is still stored
    const auto s = textEditor_->session();
    settings->setBool  ("text_editor_page2", s.page2);
    settings->setBool  ("text_editor_col80", s.col80);
    settings->setInt   ("text_editor_zoom",  s.zoomIdx);
    settings->setBool  ("text_editor_fit",   s.fit);
    settings->setInt   ("text_editor_attr",  s.attr);
    settings->setInt   ("text_editor_char",  s.current);
    settings->setString("text_editor_dir",   s.browserDir);
}
