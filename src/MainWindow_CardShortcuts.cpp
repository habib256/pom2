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

// Devices menus for graphics, MEGA Audio and Z80 / CP/M cards.
// The palette actions are built in commandpalette/CardShortcutCommands.h.
//
// Shortcuts onto Slot Configuration's state, not a second configuration:
// what is offered and where it goes is the policy in CardShortcutMenu.h; a
// plug goes through `applySlotChanges`, the panel's own Apply transaction
// (persist, rebuild, every key back on a refusal); a model switch on a
// plugged Chat Mauve goes through the Le Chat Mauve panel's path; the
// Premium SoftCard through `applyFirmwareToggle` (SettingRebuild.h). A slot
// holding another card is never taken without asking.

#include "MainWindow.h"
#include "cardshortcuts/MegaAudioPlan.h"

#include "ApplicardCard.h"
#include "Apple2Display.h"
#include "cardshortcuts/CardShortcuts_ImGui.h"
#include "DevicePanelCoordinator.h"
#include "EmulationController.h"
#include "IconsFontAwesome6.h"
#include "LeChatMauveCard.h"
#include "LeChatMauve_ImGui.h"
#include "Logger.h"
#include "Memory.h"
#include "Mockingboard.h"
#include "PanelCatalog.h"
#include "Pom2Theme.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SlotCardCatalog.h"
#include "SlotConfigurationCoordinator.h"
#include "SlotConnectors.h"
#include "SystemProfile.h"
#include "VidexUltratermCard.h"

#include "imgui.h"

#include <array>
#include <cstddef>
#include <string>
#include <utility>

namespace {

bool ultratermRomsPresent()
{
    using C = VidexUltratermCard;
    auto both = [](const char* fw, const char* chars) {
        return !pom2::findResource(fw).empty() && !pom2::findResource(chars).empty();
    };
    return both(C::kRomPath, C::kCharPath) || both(C::kRomPathEnh, C::kCharPathEnh);
}

std::string slotWord(int slot)
{
    return "slot " + std::to_string(slot);
}

}  // namespace

pom2::CardShortcutMachine MainWindow::cardShortcutMachine() const
{
    pom2::CardShortcutMachine m;
    m.cfg = &pom2::profileConfig(activeProfile);
    m.plan = slotCards;
    // A card the live bus holds where the saved plan has none (a FujiNet the
    // CLI moved to a free slot, an HDV card plugged for a positional boot)
    // counts as occupying its slot: planned from slotCards alone, a shortcut
    // plugged over it without asking and the rebuild lost it (bug hunt
    // 2026-12-09). Planning only: the draft still starts from slotCards.
    {
        auto st = controller->lockState();
        const auto live = slotConfigCoordinator_->captureLive(st.memory().slotBus());
        for (std::size_t s = 1; s < m.plan.size(); ++s)
            if (m.plan[s].empty() && live.plugged(static_cast<int>(s)))
                m.plan[s] = live.keys[s].empty() ? live.names[s] : live.keys[s];
    }
    m.chatMauveVariant = settings->getString("chatmauve_variant", "");
    m.videotermRoms = pom2::videotermRomsPresent();
    m.ultratermRoms = ultratermRomsPresent();
    m.applicardRom = !pom2::findResource(ApplicardCard::kRomPath).empty();
    m.stagedSlotChanges = stagedSlotChangeCount();
    return m;
}

int MainWindow::stagedSlotChangeCount() const
{
    // The panel seeds its draft on its first frame after a rebuild; until
    // then there is nothing staged, whatever the coordinator's copy says.
    if (!slotDraftInited_) return 0;
    const auto& draft = slotConfigCoordinator_->draft();
    const int videotermChanges = draft[3] == "videoterm"
        ? static_cast<int>(videotermRomDraft_[0].has_value()) +
          static_cast<int>(videotermRomDraft_[1].has_value()) : 0;
    return videotermChanges + pom2::pendingChangeCount(
        pom2::profileConfig(activeProfile), draft,
        slotCards, chatMauveVariantDraft_,
        settings->getString("chatmauve_variant", "feline"), ramWorksDraft_,
        settings->getInt("ramworks_banks", 1));
}

void MainWindow::showRgbMonitor()
{
    const auto cur = display->getHiResMode();
    if (cur == Apple2Display::HiResMode::ChatMauveRGB) return;
    gfxPreRgbMode_ = cur;
    gfxRgbRemembered_ = true;
    // Synced: the AI server's /screen walks the buffers setHiResMode clears.
    display->setHiResModeSynced(Apple2Display::HiResMode::ChatMauveRGB);
}

void MainWindow::setCardMonitorSwitch(int sel)
{
    if (sel < 0 || sel > 2) return;
    settings->setInt("card_monitor_switch", sel);
    if (!settingsReadOnly()) settings->save();
    auto st = controller->lockState();
    display->setCardMonitor(static_cast<Apple2Display::CardMonitor>(sel));
}

void MainWindow::leaveRgbMonitorWithoutCard()
{
    // The RGB monitor without its card silently decodes as NTSC; give back
    // the pipeline the menu replaced, or the default one.
    if (display->getHiResMode() == Apple2Display::HiResMode::ChatMauveRGB &&
        !devicePanelCoordinator_->captureInventory().chatMauvePlugged()) {
        display->setHiResModeSynced(gfxRgbRemembered_
                                        ? gfxPreRgbMode_
                                        : Apple2Display::HiResMode::ColorCompositeOE);
    }
    gfxRgbRemembered_ = false;
}

bool MainWindow::plugCardShortcut(const pom2::CardShortcut& c, int slot)
{
    const std::array<std::string, 8> before = slotCards;
    const auto draft = pom2::cardShortcutDraft(slotCards, slot, c.cardKey);
    const std::string variant = (c.cardKey == "chatmauve") ? c.variant : std::string();
    if (!applySlotChanges(draft, variant, -1)) {
        // applySlotChanges explains a settings failure itself; a refused
        // rebuild is explained by restartEmulationFromSettings's own log.
        if (tapeStatusUntil < lastFrameTime) {
            tapeStatusMessage = "Could not plug the " + c.label +
                                " — the machine was kept as it was.";
            tapeStatusUntil = lastFrameTime + 8.0;
        }
        pom2::log().warn("Slots", "Card shortcut: " + c.label + " into " +
                         slotWord(slot) + " refused");
        return false;
    }
    if (c.picture == pom2::CardPicture::RgbMonitor) showRgbMonitor();
    // Plugged OVER the Chat Mauve (the "which slot?" question): the RGB
    // monitor lost its card exactly as with a removal (bug hunt 2026-11-29).
    else if (pom2::rgbCardLeavesPlan(before, slotCards)) leaveRgbMonitorWithoutCard();
    tapeStatusMessage = c.label + " plugged into " + slotWord(slot) +
                        " — the machine cold-booted.";
    tapeStatusUntil = lastFrameTime + 6.0;
    pom2::log().info("Slots", "Card shortcut: " + c.label + " -> " + slotWord(slot));
    return true;
}

bool MainWindow::unplugCardShortcut(int slot)
{
    if (slot < 1 || slot > 7) return false;
    const std::string key = slotCards[static_cast<std::size_t>(slot)];
    if (!pom2::isGraphicsCardKey(key) && !pom2::isZ80CardKey(key)) return false;
    const auto draft = pom2::cardShortcutDraft(slotCards, slot, std::string());
    if (!applySlotChanges(draft, std::string(), -1)) {
        if (tapeStatusUntil < lastFrameTime) {
            tapeStatusMessage = std::string("Could not remove the ") +
                                pom2::cardLabelForKey(key) +
                                " — the machine was kept as it was.";
            tapeStatusUntil = lastFrameTime + 8.0;
        }
        return false;
    }
    if (key == "chatmauve") leaveRgbMonitorWithoutCard();
    tapeStatusMessage = std::string(pom2::cardLabelForKey(key)) + " removed from " +
                        slotWord(slot) + " — the machine cold-booted.";
    tapeStatusUntil = lastFrameTime + 6.0;
    return true;
}

bool MainWindow::switchChatMauveModel(const std::string& variant)
{
    LeChatMauveCard::Variant v;
    if (!LeChatMauveCard::parseVariant(variant, v)) return false;
    if (!devicePanelCoordinator_->captureInventory().chatMauvePlugged()) return false;
    // The Le Chat Mauve panel's own path: the card switches under the state
    // lock (another model is another board, powered up — its own latch
    // state), and `chatmauve_variant` is written on a slotted machine only.
    pom2::LeChatMauve_ImGui::FrameResult r;
    r.requestVariant = true;
    r.variantTo = v;
    devicePanelCoordinator_->applyChatMauve(r);
    if (!settingsReadOnly()) settings->save();
    showRgbMonitor();
    tapeStatusMessage = std::string("RGB card switched to ") +
                        LeChatMauveCard::variantLabel(v) + " (live, no reboot).";
    tapeStatusUntil = lastFrameTime + 6.0;
    return true;
}

void MainWindow::requestCardShortcut(const pom2::CardShortcut& c,
                                     const pom2::CardShortcutMachine& m)
{
    const pom2::CardShortcutPlan plan = pom2::planCardShortcut(c, m);
    switch (plan.step) {
    case pom2::CardShortcutStep::Nothing:
        // Already there. The user asked to SEE it: an RGB card's picture is
        // on the RGB monitor.
        if (c.picture == pom2::CardPicture::RgbMonitor && plan.slot > 0)
            showRgbMonitor();
        return;
    case pom2::CardShortcutStep::Refused:
        tapeStatusMessage = c.label + ": " + plan.reason + ".";
        tapeStatusUntil = lastFrameTime + 6.0;
        return;
    case pom2::CardShortcutStep::SwitchModel:
        (void)switchChatMauveModel(c.variant);
        return;
    case pom2::CardShortcutStep::Plug:
    case pom2::CardShortcutStep::AskSlot:
        if (!plan.needsConfirm()) {
            (void)plugCardShortcut(c, plan.slot);
            return;
        }
        cardConfirm_ = {};
        cardConfirm_.choice = c;
        cardConfirm_.plan = plan;
        return;
    }
}

void MainWindow::requestCardShortcutRemoval(int slot, const pom2::CardShortcutMachine& machine)
{
    if (slot < 1 || slot > 7) return;
    const std::string key = slotCards[static_cast<std::size_t>(slot)];
    // The menus' own rule — a graphics / Z80 card, never a profile's
    // built-in (the //c PAL's adapter) — not just the key family.
    if (!pom2::cardShortcutRemovalStillHolds(machine, slot, key)) return;
    if (machine.stagedSlotChanges == 0) {
        (void)unplugCardShortcut(slot);
        return;
    }
    cardConfirm_ = {};
    cardConfirm_.removeSlot = slot;
    cardConfirm_.removeKey = key;
}

bool MainWindow::premiumSoftCardTicked()
{
    bool psc = settings->getBool("premium_softcard", false);
    // A loaded session is the machine it describes, and a session never
    // holds the aux-slot card (captureSession refuses it): the tick follows
    // the hardware there, not the saved option, which used to read
    // "installed" over a machine without the card. Ticking it rebuilds from
    // the settings, which re-seats it.
    if (psc && sessionMachineActive_) {
        auto st = controller->lockState();
        psc = st.memory().slotBus().peripheral(0) != nullptr;   // only it uses slot 0
    }
    return psc;
}

void MainWindow::renderGraphicsCardMenu()
{
    // Devices ▸ Graphics cards (owner, 2026-11-29): every RGB / video card
    // valid on this machine, each Le Chat Mauve model its own row. The same
    // rows as the palette's "Graphics card: …" and the same path: a plug
    // goes through Slot Configuration's Apply, an occupied slot asks first.
    // Its first home, Display ▸ Graphics card, was removed the same day; the
    // monitor that shows a card stays in Display and in the Card Monitor.
    pom2::openMenuIfAsked(ICON_FA_DISPLAY "  Graphics cards");
    if (!ImGui::BeginMenu(ICON_FA_DISPLAY "  Graphics cards")) return;

    // The graphics cards' own panels first (Le Chat Mauve's settings window:
    // it sat under "Other cards" until 2026-11-29), then the cards to plug.
    bool anyPanel = false;
    for (const pom2::PanelInfo& info : pom2::kPanelCatalog)
        if (info.group == pom2::PanelGroup::DevGraphics) { panelMenuItem(info.id); anyPanel = true; }
    if (anyPanel) pom2::menuHeading("Plug a card");

    const pom2::CardShortcutMachine m = cardShortcutMachine();
    const auto selected = pom2::cardshortcuts::drawGraphics(m);
    ImGui::EndMenu();
    if (selected) applyCardShortcutAction(*selected, m);
}

void MainWindow::renderMegaAudioMenu()
{
    if (pom2::profileConfig(activeProfile).noPhysicalSlots) {
        bool changed = false, held = false;
        {
            auto state = controller->lockState();
            auto* mb = dynamic_cast<MockingboardCard*>(state.memory().slotBus().peripheral(3));
            if (!mb || !mb->isMockingboard4c()) return;
            held = mb->heldCoarseReadback();
        }
        if (ImGui::MenuItem("Mockingboard 4c: YM-style readback", nullptr, &held)) {
            auto state = controller->lockState();
            auto* mb = dynamic_cast<MockingboardCard*>(state.memory().slotBus().peripheral(3));
            if (mb && mb->isMockingboard4c()) {
                mb->setAyChip(held ? pom2::Ay3_8910::Chip::HeldCoarse : pom2::Ay3_8910::Chip::Ay8912);
                // The guest reads it (R1/R3/R5: a whole byte or the low
                // nibble) and a session carries it: a recording or a Step
                // Back across the toggle would replay the other part. Same
                // barrier as VidHD's colours (bug hunt 2026-12-22).
                controller->noteChangedByHand();
                changed = true;
            }
        }
        if (changed && !sessionMachineActive_ && !settingsReadOnly()) {
            settings->setBool("iic_psg_held_readback", held);
            settings->save();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Read all eight bits of R1, R3 and R5 until reselected.\n"
                              "Changes register probes only. The sound model stays unchanged.");
        return;
    }
    if (!ImGui::BeginMenu("MEGA Audio")) return;
    const auto m = cardShortcutMachine();
    for (bool full : {false, true}) {
        const auto plan = pom2::planMegaAudio(m, full);
        const char* label = full ? "Install both Mockingboards + ALF + SAM"
                                 : "Install both Mockingboards";
        if (ImGui::MenuItem(label, nullptr, false, plan.available && !settingsReadOnly())) {
            ImGui::EndMenu();
            auto draft = slotCards;
            for (std::size_t s = 1; s < draft.size(); ++s)
                if (!plan.add[s].empty()) draft[s] = plan.add[s];
            if (applySlotChanges(draft, {}, -1)) {
                tapeStatusMessage = "MEGA Audio: " + plan.summary;
                tapeStatusUntil = lastFrameTime + 8.0;
            }
            return;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", settingsReadOnly() ? "Read-only settings" : plan.summary.c_str());
    }
    ImGui::Separator();
    const auto selected = pom2::cardshortcuts::drawMegaAudio(m);
    ImGui::EndMenu();
    if (selected) applyCardShortcutAction(*selected, m);
}

void MainWindow::renderZ80CardMenu()
{
    if (!ImGui::BeginMenu(ICON_FA_MICROCHIP "  Z80 / CP/M cards")) return;

    const pom2::CardShortcutMachine m = cardShortcutMachine();
    const auto selected = pom2::cardshortcuts::drawZ80(m, premiumSoftCardTicked());
    ImGui::EndMenu();
    if (selected) applyCardShortcutAction(*selected, m);
}

void MainWindow::applyCardShortcutAction(const pom2::CardShortcutAction& action,
                                         const pom2::CardShortcutMachine& machine)
{
    if (const auto* card = std::get_if<pom2::CardShortcut>(&action))
        requestCardShortcut(*card, machine);
    else if (const auto* removal = std::get_if<pom2::CardShortcutRemoval>(&action))
        requestCardShortcutRemoval(removal->slot, machine);
    else if (const auto* monitor = std::get_if<pom2::CardMonitorChoice>(&action))
        setCardMonitorSwitch(monitor->position);
    else if (std::holds_alternative<pom2::PremiumSoftCardToggle>(action))
        applyFirmwareToggle("premium_softcard", premiumSoftCardTicked() ? "false" : "true");
    else if (const auto* inspect = std::get_if<pom2::InspectMegaAudio>(&action)) {
        mockingboardPanelSlot_ = inspect->slot;
        show(pom2::PanelId::Mockingboard) = true;
        ImGui::SetWindowFocus("Mockingboard (VIA + AY state)");
    }
}

void MainWindow::renderCardShortcutConfirm()
{
    using pom2::cardshortcuts::Answer;
    if (!cardConfirm_.pending()) return;
    const auto result = pom2::cardshortcuts::drawConfirm(cardConfirm_, cardShortcutMachine());
    if (result.answer == Answer::Pending) return;

    // Close the question before invoking a rebuild that may open its own modal.
    const auto question = std::exchange(cardConfirm_, {});
    if (result.answer == Answer::Stale) {
        tapeStatusMessage = "The machine changed while the card question was open: "
                            "nothing was plugged or removed.";
        tapeStatusUntil = lastFrameTime + 6.0;
    } else if (result.answer == Answer::Accepted) {
        if (question.removal()) (void)unplugCardShortcut(result.slot);
        else (void)plugCardShortcut(question.choice, result.slot);
    }
}
