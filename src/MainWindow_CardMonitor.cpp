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

// The card monitor: what reaches the screen when a card has its own picture
// (Videx Videoterm, UltraTerm, VidHD, E-Z Color), and a second monitor that
// always shows that picture — a tab next to the Apple II Screen, opened when
// such a card is plugged (the screen tab stays in front; the screen itself
// can never be closed).
//
// A Videoterm reaches the monitor through Videx's Soft Video Switch: the
// card's 80 columns while annunciator 0 is high and the machine is in text,
// the Apple's video otherwise ([B] Videoterm manual 6-6; SVS-000 schematic, VidexVideotermCard.h).
// Software that leaves 80 columns without turning AN0 off — Merlin's VID 0 —
// keeps the stale 80-column screen up on the real machine. Owners without
// the switch used a manual one or two monitors. The four choices here are
// those set-ups, as sbabcoc's ReplicApple2Plus offers them: the switch,
// Apple video only, card video only, and two monitors (the Apple's video in
// the main window, the card's in this panel).

#include "MainWindow.h"
#include "Apple2Display.h"
#include "CardVideoSource.h"
#include "CpuClock.h"
#include "EmulationController.h"
#include "EzColorCard.h"
#include "Logger.h"
#include "Pom2GL.h"
#include "Settings.h"
#include "VidHDCard.h"

#include "imgui.h"

#include <algorithm>
#include <vector>

void MainWindow::applyCardMonitorSetting()
{
    const int m = std::clamp(settings->getInt("card_monitor_switch", 0), 0, 2);
    display->setCardMonitor(static_cast<Apple2Display::CardMonitor>(m));
}

void MainWindow::plugCardVideoSource(pom2::CardVideoSource* card, int slot, const char* key)
{
    if (!card) return;
    // A VidHD's Control Panel preferences are POM2's (VidHDPreferences.h): a
    // card a session rebuilt was made without them.
    if (auto* vidhd = dynamic_cast<VidHDCard*>(card))
        vidhd->setPreferences(pom2::vidhd::loadPreferences(*settings));
    pom2::CardVideoSource* screen = display->cardVideoSource();
    if (screen && screen != card)
        pom2::log().warn("Slots", std::string("Two cards with a picture of their own; slot ") +
                         std::to_string(slot) + " (" + key + ") shares the monitors "
                         "(the Apple II Screen goes to the card that can take it, the Card "
                         "Monitor to the other)");
    const std::string cardKey = std::to_string(slot) + ":" + key;
    pom2::CardVideoSource* const onScreen = pom2::preferScreenSource(screen, card);
    // The card that did NOT get the Apple II Screen, and its name.
    pom2::CardVideoSource* const other = (onScreen == card) ? screen : card;
    const std::string otherKey = (onScreen == card) ? cardScreenKey_ : cardKey;
    display->setCardVideoSource(onScreen);
    if (onScreen == card) cardScreenKey_ = cardKey;
    if (pom2::preferPanelSource(cardPanelSource_, card) == card) {
        cardPanelSource_ = card;
        cardPanelKey_ = cardKey;
    }
    // Two cards that can both take the monitor (UltraTerm + VidHD): both
    // preferences picked the later slot, and the earlier card's picture was
    // shown nowhere — against the line logged above (bug hunt 2026-11-18).
    if (other && other != onScreen && cardPanelSource_ == onScreen) {
        cardPanelSource_ = other;
        cardPanelKey_ = otherKey;
    }
    // ...and the display hears both: the Apple II Screen follows whichever
    // of the two is asserting its picture, frame by frame, instead of the
    // later slot alone (Apple2Display::cardVideoFor). After the source —
    // setCardVideoSource drops an alternate it is handed as the source.
    if (other && other != onScreen && other->takesMonitor() && onScreen->takesMonitor())
        display->setCardVideoAlternate(other);
}

void MainWindow::clearCardVideoSources()
{
    display->setCardVideoSource(nullptr);
    cardPanelSource_ = nullptr;
    cardPanelKey_.clear();
    cardScreenKey_.clear();
}

// The E-Z Color's jumper JP2 (EzColorCard.h): where the VDP's /INT goes.
// Moved live, as a jumper moved with the power on; saved for the next plug.
void MainWindow::renderEzColorJumper()
{
    EzColorCard* ez = nullptr;
    {
        auto st = controller->lockState();
        for (int s = 1; s <= 7 && !ez; ++s)
            ez = dynamic_cast<EzColorCard*>(st.memory().slotBus().peripheral(s));
    }
    if (!ez) return;
    static const char* kItems[] = { "IRQ (pin 30, rewired, as MAME)",
                                    "NMI (pin 29, BYTE's schematic, default)",
                                    "Open (no interrupt)" };
    int cur = static_cast<int>(ez->interruptWiring());
    ImGui::SetNextItemWidth(260.0f);
    if (ImGui::Combo("E-Z Color /INT (JP2)", &cur, kItems, 3)) {
        static const char* kKeys[] = { "irq", "nmi", "open" };
        settings->setString("ezcolor_interrupt", kKeys[cur]);
        if (!settingsReadOnly()) settings->save();
        auto st = controller->lockState();
        controller->noteWiringChangedLocked();   // a recording cannot keep it
        for (int s = 1; s <= 7; ++s)
            if (auto* c = dynamic_cast<EzColorCard*>(st.memory().slotBus().peripheral(s)))
                c->setInterruptWiring(static_cast<EzColorCard::InterruptWiring>(cur));
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Where jumper JP2 takes the VDP's /INT. BYTE's schematic\n"
                          "(August 1982, Fig. 4) wires it to /NMI, the default.\n"
                          "An NMI arrives at $03FB with nothing saved (the ][+ ROM\n"
                          "saves A at $45 for an IRQ) and SEI cannot mask it: a\n"
                          "handler that reads $C0n1 can tear a register pair.");
}

void MainWindow::renderCardMonitorPanel()
{
    // A card that brings its own monitor offers it as a tab next to the
    // Apple II Screen the moment it is plugged; the screen stays the tab in
    // front. Closing the tab sticks until the next such card is plugged —
    // a card by slot and kind, so a Slot Config apply or a profile switch
    // that rebuilds the same card does not bring a closed tab back.
    if (pom2::shouldOfferCardMonitor(lastCardMonitorKey_, cardPanelKey_)
        && !show(pom2::PanelId::CardMonitor)) {
        show(pom2::PanelId::CardMonitor) = true;
        focusScreenFrames_ = 3;
    }
    lastCardMonitorKey_ = cardPanelKey_;
    if (!show(pom2::PanelId::CardMonitor)) return;
    // First appearance: in the Apple II Screen's dock node, as a tab. After
    // that it goes wherever the user puts it (imgui.ini).
    if (screenDockId_ != 0)
        ImGui::SetNextWindowDockID(screenDockId_, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(760, 330), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Card Monitor###cardMonitor",
                      &show(pom2::PanelId::CardMonitor))) {
        ImGui::End();
        return;
    }

    int sel = static_cast<int>(display->cardMonitor());
    bool changed = false;
    changed |= ImGui::RadioButton("Soft video switch", &sel, 0);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The card's own rule: a Videoterm shows its 80 columns while\n"
                          "AN0 is on ($C059) and the machine is in text, the Apple's\n"
                          "video otherwise. Videx's Soft Video Switch.");
    ImGui::SameLine();
    changed |= ImGui::RadioButton("Apple video", &sel, 1);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The main screen always shows the Apple's video; with this\n"
                          "panel open, that is two monitors.");
    ImGui::SameLine();
    changed |= ImGui::RadioButton("Card video", &sel, 2);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The main screen always shows the card's picture, as a\n"
                          "monitor cabled to the card alone.");
    // One setter for the panel's radios and Devices ▸
    // Graphics cards (MainWindow_CardShortcuts.cpp).
    if (changed) setCardMonitorSwitch(sel);
    renderEzColorJumper();

    // Paint under the lock — paintPicture reads the card's VRAM and CRTC —
    // and upload after.
    int w = 0, h = 0;
    bool cardPlugged = false;
    bool ownPicture = true;
    {
        auto st = controller->lockState();
        const pom2::CardVideoSource* card = cardPanelSource_;
        // Two cards that can both take the monitor: the panel is the second
        // monitor, so it shows the one the Apple II Screen is NOT showing
        // this frame — the earlier slot's by default, the other when that
        // card's own switch put it on the screen.
        if (card && card == display->cardVideoOnScreen() && display->cardVideoAlternate())
            card = (card == display->cardVideoAlternate()) ? display->cardVideoSource()
                                                           : display->cardVideoAlternate();
        cardPlugged = card != nullptr;
        // A VidHD with Super Hi-Res off has no picture of its own: its HDMI
        // carries the Apple's modes, which the main screen shows. Painting
        // here would read aux RAM as SHR (bug hunt 2026-12-17).
        ownPicture = !card || card->hasOwnPictureNow();
        if (card && ownPicture) {
            w = card->pictureWidth();
            h = card->pictureHeight();
            const std::size_t count = w > 0 && h > 0
                ? static_cast<std::size_t>(w) * static_cast<std::size_t>(h) : 0;
            // A card that froze its picture ($C06E) keeps the last one here too.
            if (count && !(card->holdsPicture() && cardMonitorPixels_.size() == count &&
                           cardMonitorEpoch_ == card->pictureEpoch())) {
                cardMonitorPixels_.resize(count);
                cardMonitorEpoch_ = card->pictureEpoch();
                card->paintPicture(cardMonitorPixels_.data(), 0xFFFFFFFFu, 0xFF000000u,
                                   st.memory().videoNow(),
                                   pom2VideoTiming(st.memory().videoStandard()).cpuClockHz);
            }
        }
    }
    if (cardPlugged && !ownPicture) {
        ImGui::TextDisabled("Super Hi-Res is off: the card shows the Apple's video\n"
                            "(main screen).");
        ImGui::End();
        return;
    }
    if (cardPlugged && (w <= 0 || h <= 0)) {
        ImGui::TextDisabled("The card's display controller is not programmed yet: start its\n"
                            "firmware (PR#n, n its slot).");
        ImGui::End();
        return;
    }
    if (w <= 0 || h <= 0) {
        ImGui::TextDisabled("No card with its own picture is plugged (Videx Videoterm\n"
                            "on a ][ / ][+, UltraTerm, VidHD, E-Z Color).");
        ImGui::End();
        return;
    }
    if (!cardMonitorTex_) {
        GLuint tex = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        cardMonitorTex_ = tex;
        cardMonitorTexW_ = cardMonitorTexH_ = 0;
    }
    glBindTexture(GL_TEXTURE_2D, cardMonitorTex_);
    // The storage only when the size changes; the pixels every frame. It
    // was reallocated 60 times a second (bug hunt 2026-12-09).
    if (w != cardMonitorTexW_ || h != cardMonitorTexH_) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     cardMonitorPixels_.data());
        cardMonitorTexW_ = w;
        cardMonitorTexH_ = h;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE,
                        cardMonitorPixels_.data());
    }

    // Fit, keeping the card's aspect (its pixels are not square: a
    // Videoterm is 720 × 216 for a 4:3 tube).
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float aspect = 4.0f / 3.0f;
    float dw = avail.x, dh = avail.x / aspect;
    if (dh > avail.y) { dh = avail.y; dw = dh * aspect; }
    if (dw > 1.0f && dh > 1.0f)
        ImGui::Image(static_cast<ImTextureID>(static_cast<intptr_t>(cardMonitorTex_)),
                     ImVec2(dw, dh));
    ImGui::End();
}
