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

// The VidHD's Control Panel, as a POM2 panel (Devices ▸ Graphics cards),
// offered while a VidHD is plugged. The card's own panel is drawn by its
// firmware over the HDMI picture when the guest reads Ctrl-6 ([B] VidHD
// Manual 1.2 p. 3); POM2 gives the same choices here instead, and — behind
// the setting `vidhd_ctrl6_panel`, off by default — opens this panel when
// the host types Ctrl-6 (the guest receives the key too, as on the card).
// The rules (choices, settings spelling, what each one does) are
// VidHDPreferences.h's, pinned by `vidhd_preferences`; the window is
// VidHD_ImGui.cpp; this file reads the card and applies the user's changes
// under the state lock, and saves the settings after it.

#include "MainWindow.h"
#include "EmulationController.h"
#include "Settings.h"
#include "VidHDCard.h"
#include "VidHDPreferences.h"
#include "VidHD_ImGui.h"

namespace {

VidHDCard* findVidHd(Memory& mem, int wantSlot = 0)
{
    for (int s = 1; s <= 7; ++s) {
        if (wantSlot && s != wantSlot) continue;
        if (auto* v = dynamic_cast<VidHDCard*>(mem.slotBus().peripheral(s))) return v;
    }
    return nullptr;
}

}  // namespace

bool MainWindow::vidhdPlugged() const
{
    auto st = controller->lockState();
    return findVidHd(st.memory()) != nullptr;
}

void MainWindow::noteVidHdControlPanelKey()
{
    // The host typed Ctrl-6 (the //e's $1E). On the card the firmware sees
    // the guest READ it and draws its panel, pausing the 6502 ([B] manual
    // p. 3). POM2 opens this panel instead, without pausing and whether or
    // not the guest reads the keyboard — so it is an opt-in.
    if (!settings->getBool("vidhd_ctrl6_panel", false) || !vidhdPlugged()) return;
    show(pom2::PanelId::VidHD) = true;
}

void MainWindow::renderVidHdPanel()
{
    if (!show(pom2::PanelId::VidHD)) return;
    pom2::VidHdPanelView v;
    {
        auto st = controller->lockState();
        const VidHDCard* card = findVidHd(st.memory());
        if (!card) return;   // unplugged: the panel has nothing to show
        v.slot = card->getSlot();
        v.prefs = card->preferences();
        v.text = card->panelTextColour();
        v.background = card->screenColor() & 0x0F;
        v.border = card->borderColor() & 0x0F;
        const uint8_t regs[8] = { card->monoColor(), card->screenColor(), card->newVideo(),
                                  card->langSel(), card->borderColor(), card->shadow(),
                                  card->stateReg(), card->pauseMask() };
        for (int i = 0; i < 8; ++i) v.regs[i] = regs[i];
        v.paused = card->paused();
    }
    v.ctrl6 = settings->getBool("vidhd_ctrl6_panel", false);

    const pom2::VidHdPanelResult r = pom2::renderVidHdPanelWindow(v, &show(pom2::PanelId::VidHD));

    if (r.prefsChanged || r.textChanged || r.backChanged || r.borderChanged) {
        auto st = controller->lockState();
        if (VidHDCard* card = findVidHd(st.memory(), v.slot)) {
            if (r.prefsChanged)  card->setPreferences(r.prefs);
            if (r.textChanged)   card->setPanelTextColour(r.text);
            if (r.backChanged)   card->setPanelBackground(r.background);
            if (r.borderChanged) card->setPanelBorder(r.border);
            // The colours land in $C022 / $C034's images, which a session and
            // the replay witness carry: a recording or a Step Back cannot
            // reproduce them (bug hunt 2026-12-17). The preferences are
            // settings, outside the machine.
            if (r.textChanged || r.backChanged || r.borderChanged)
                controller->noteChangedByHand();
        }
    }
    // Settings after the lock: a save is file I/O.
    if (r.prefsChanged) pom2::vidhd::storePreferences(*settings, r.prefs);
    if (r.ctrl6Changed) settings->setBool("vidhd_ctrl6_panel", r.ctrl6);
    if ((r.prefsChanged || r.ctrl6Changed) && !settingsReadOnly()) settings->save();
}
