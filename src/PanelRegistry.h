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

// PanelRegistry — where a panel's visibility LIVES, and what it can do now.
//
// `PanelCatalog.h` says what a panel is (id, title, menu group, settings key,
// tooltip). This holds the two things that only exist while the emulator is
// running: whether the panel is open, and the callbacks that depend on the
// live machine — is its card plugged (greys the row), what does its label read
// when the label carries a slot number, and how does it draw.
//
// The registry owns the flags, indexed by PanelId; the menus, the palette, the
// settings load/save and the browser's chrome-light startup are all views of it.
// UI thread only: a panel's visibility is not emulator state.

#ifndef POM2_PANEL_REGISTRY_H
#define POM2_PANEL_REGISTRY_H

#include "PanelCatalog.h"

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace pom2 {

class PanelRegistry {
public:
    /// What a panel can do that only the running machine knows.
    /// Every member needs its default initialiser, the std::functions too:
    /// callers brace-initialise only the fields they mean (`RT{ title }`),
    /// which is otherwise a -Wmissing-field-initializers warning.
    struct Runtime {
        /// Runtime label, when the static title is not the whole story (a slot
        /// number, "no card plugged"). Empty → the catalog's title.
        std::function<std::string()> dynamicTitle = {};
        /// False greys the menu row and disables the palette entry. Empty →
        /// always available.
        std::function<bool()> available = {};
        /// Draws the panel. Called only while it is visible.
        std::function<void()> draw = {};
        /// Called every frame, open or closed (the panels that ask for it:
        /// MainWindow_Panels.cpp). For a panel that has to see its own CLOSE:
        /// the //e keyboard latches Open-Apple / Solid-Apple, and a latch that
        /// outlives its window is a key the guest holds forever. Such a panel
        /// keeps its own visibility guard and does its teardown on the edge.
        bool drawAlways = false;
        /// Offered nowhere in the UI — not greyed, absent. For a panel whose
        /// whole subsystem is compiled out on this platform (the AI control
        /// server under Emscripten), where a greyed row would advertise a
        /// feature that cannot exist rather than one that is unplugged.
        bool hidden = false;
    };

    /// Fresh-install visibility comes from the catalog, so "which panels does
    /// a new user see" is answered in the same table as everything else.
    PanelRegistry()
    {
        for (const PanelInfo& p : kPanelCatalog)
            visible_[index(p.id)] = p.defaultOpen;
    }

    // ── Visibility ───────────────────────────────────────────────────────
    bool& visible(PanelId id) { return visible_[index(id)]; }
    bool  visible(PanelId id) const { return visible_[index(id)]; }

    // ── Runtime behaviour ────────────────────────────────────────────────
    /// Attach the live bits. Every field is optional; a panel that needs none
    /// of them (no card to check, a fixed title, drawn by the caller) simply
    /// never appears in the binding table.
    void bind(PanelId id, Runtime rt) { runtime_[index(id)] = std::move(rt); }
    void setDraw(PanelId id, std::function<void()> draw, bool always = false)
    {
        runtime_[index(id)].draw       = std::move(draw);
        runtime_[index(id)].drawAlways = always;
    }
    void hideFromUi(PanelId id) { runtime_[index(id)].hidden = true; }
    bool hidden(PanelId id) const { return runtime_[index(id)].hidden; }

    /// Label to draw: the dynamic one when there is one, else the catalog's.
    std::string title(PanelId id) const;
    /// Whether the panel can be opened at all right now.
    bool available(PanelId id) const;

    // ── The derived views ────────────────────────────────────────────────
    /// Every panel that carries a settings key, in catalog order.
    void forEachPersisted(
        const std::function<void(const char* key, bool& flag)>& fn);

    /// Draw every visible panel (and the drawAlways ones), in catalog order.
    void drawAll();

    /// Close every panel: the browser build's chrome-light startup.
    void hideAll();

    /// Panels with no `draw` — i.e. declared in the catalog and drawn by
    /// nobody. Checked at startup, because the symptom is a menu row that
    /// opens nothing.
    std::vector<std::string> undrawn() const;

private:
    static constexpr std::size_t index(PanelId id)
    {
        return static_cast<std::size_t>(id);
    }

    std::array<bool, kPanelCount>    visible_{};
    std::array<Runtime, kPanelCount> runtime_{};
};

}  // namespace pom2

#endif  // POM2_PANEL_REGISTRY_H
