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

// MainWindow_CardShortcuts — two menus that reach a family of cards without
// going through Slot Configuration (2026-11-28), and their palette rows:
//
//   * Graphics card — every RGB / video card valid on this machine, each Le
//     Chat Mauve model its own entry, the slot it goes into, and the monitor
//     that shows it. In DEVICES ▸ Graphics cards since 2026-11-29 (and the
//     palette's "Graphics card: …" rows, ids `gfx.…`); its first home,
//     Display ▸ Graphics card, was removed that day. Older comments that say
//     "Display ▸ Graphics card" mean this menu.
//   * Devices ▸ Z80 / CP/M cards — the four Z80 slot cards and the Premium
//     SoftCard //e (the aux-slot one, a setting), all in one place. Devices,
//     with the other kinds of device: a CP/M card has no monitor to pair with.
//
// Shortcuts onto Slot Configuration's state, not a second configuration:
// what is offered and where it goes is the policy in CardShortcutMenu.h; a
// plug goes through `applySlotChanges`, the panel's own Apply transaction
// (persist, rebuild, every key back on a refusal); a model switch on a
// plugged Chat Mauve goes through the Le Chat Mauve panel's path; the
// Premium SoftCard through `applyFirmwareToggle` (SettingRebuild.h). A slot
// holding another card is never taken without asking.

#include "MainWindow.h"

#include "ApplicardCard.h"
#include "Apple2Display.h"
#include "CardShortcutMenu.h"
#include "DevicePanelCoordinator.h"
#include "EmulationController.h"
#include "IconsFontAwesome6.h"
#include "LeChatMauveCard.h"
#include "LeChatMauve_ImGui.h"
#include "Logger.h"
#include "Memory.h"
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
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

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

/// Every shortcut, both menus: ids are unique across them.
std::vector<pom2::CardShortcut> allShortcuts(const pom2::CardShortcutMachine& m)
{
    std::vector<pom2::CardShortcut> all = pom2::graphicsCardChoices(m);
    for (auto& c : pom2::megaAudioChoices(m)) all.push_back(std::move(c));
    for (auto& c : pom2::z80CardChoices(m)) all.push_back(std::move(c));
    return all;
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

void MainWindow::requestCardShortcut(const std::string& choiceId)
{
    const pom2::CardShortcutMachine m = cardShortcutMachine();
    const auto choices = allShortcuts(m);
    const pom2::CardShortcut* c = pom2::findCardShortcut(choices, choiceId);
    if (!c) return;
    const pom2::CardShortcutPlan plan = pom2::planCardShortcut(*c, m);
    switch (plan.step) {
    case pom2::CardShortcutStep::Nothing:
        // Already there. The user asked to SEE it: an RGB card's picture is
        // on the RGB monitor.
        if (c->picture == pom2::CardPicture::RgbMonitor && plan.slot > 0)
            showRgbMonitor();
        return;
    case pom2::CardShortcutStep::Refused:
        tapeStatusMessage = c->label + ": " + plan.reason + ".";
        tapeStatusUntil = lastFrameTime + 6.0;
        return;
    case pom2::CardShortcutStep::SwitchModel:
        (void)switchChatMauveModel(c->variant);
        return;
    case pom2::CardShortcutStep::Plug:
    case pom2::CardShortcutStep::AskSlot:
        if (!plan.needsConfirm()) {
            (void)plugCardShortcut(*c, plan.slot);
            return;
        }
        cardConfirm_ = CardShortcutConfirm{};
        cardConfirm_.choice = *c;
        cardConfirm_.plan = plan;
        cardConfirm_.openRequested = true;
        return;
    }
}

void MainWindow::requestCardShortcutRemoval(int slot)
{
    if (slot < 1 || slot > 7) return;
    const std::string key = slotCards[static_cast<std::size_t>(slot)];
    // The menus' own rule — a graphics / Z80 card, never a profile's
    // built-in (the //c PAL's adapter) — not just the key family.
    if (!pom2::cardShortcutRemovalStillHolds(cardShortcutMachine(), slot, key)) return;
    if (stagedSlotChangeCount() == 0) {
        (void)unplugCardShortcut(slot);
        return;
    }
    cardConfirm_ = CardShortcutConfirm{};
    cardConfirm_.removal = true;
    cardConfirm_.removeSlot = slot;
    cardConfirm_.removeKey = key;
    cardConfirm_.openRequested = true;
}

namespace {

/// One shortcut as a menu row: the slot on the right, the reason it is
/// greyed or what a click will do in the tooltip.
template <class Request>
void shortcutMenuItem(const pom2::CardShortcut& c, const pom2::CardShortcutMachine& m,
                      Request&& request)
{
    std::string hint;
    if (c.builtIn)                   hint = "built in";
    else if (c.active)               hint = slotWord(c.slot);
    else if (!c.unavailable.empty()) hint.clear();
    else if (c.slot > 0)             hint = "-> " + slotWord(c.slot);
    else                             hint = "choose a slot";
    if (ImGui::MenuItem(c.label.c_str(), hint.empty() ? nullptr : hint.c_str(),
                        c.active, c.unavailable.empty()))
        request(c.id);
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) return;
    std::string tip = c.tooltip + "\n\n";
    if (c.builtIn) {
        tip += "Built into this machine.";
    } else if (!c.unavailable.empty()) {
        tip += "Not on this machine: " + c.unavailable + ".";
    } else {
        const pom2::CardShortcutPlan p = pom2::planCardShortcut(c, m);
        switch (p.step) {
        case pom2::CardShortcutStep::Nothing:
            tip += "Plugged in " + slotWord(p.slot) + ".";
            if (c.picture == pom2::CardPicture::RgbMonitor)
                tip += " A click shows the RGB monitor.";
            break;
        case pom2::CardShortcutStep::SwitchModel:
            tip += "The RGB card in " + slotWord(p.slot) + " becomes this model\n"
                   "at once, with no reboot (the Le Chat Mauve panel's Variant),\n"
                   "and the display switches to the RGB monitor.";
            break;
        case pom2::CardShortcutStep::Plug:
            tip += "Plugs it into " + slotWord(p.slot) + " (free). The machine\n"
                   "cold-boots, as with Slot Configuration's Apply.";
            if (c.picture == pom2::CardPicture::RgbMonitor)
                tip += "\nThe display switches to the RGB monitor.";
            break;
        case pom2::CardShortcutStep::AskSlot:
            tip += "Every slot it can use holds a card: you will be asked\n"
                   "which one it replaces.";
            break;
        case pom2::CardShortcutStep::Refused:
            tip += p.reason;
            break;
        }
        if (p.discardsStagedChanges)
            tip += "\nSlot Configuration's staged changes would be discarded (asks first).";
        if (!c.madeForMachine)
            tip += "\nNo such card was made for this machine; POM2 runs it anyway.";
    }
    ImGui::SetTooltip("%s", tip.c_str());
}

}  // namespace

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
    auto request = [this](const std::string& id) { requestCardShortcut(id); };
    for (const auto& c : pom2::graphicsCardChoices(m)) shortcutMenuItem(c, m, request);

    const auto removals = pom2::graphicsCardRemovals(m);
    if (!removals.empty()) {
        ImGui::Separator();
        for (const auto& r : removals) {
            const std::string label = ICON_FA_EJECT "  Remove the " + r.label;
            if (ImGui::MenuItem(label.c_str(), slotWord(r.slot).c_str()))
                requestCardShortcutRemoval(r.slot);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Empties %s. The machine cold-boots, as with\n"
                                  "Slot Configuration's Apply.",
                                  slotWord(r.slot).c_str());
        }
    }
    ImGui::EndMenu();
}

void MainWindow::renderMegaAudioMenu()
{
    if (!ImGui::BeginMenu("MEGA Audio")) return;
    const auto machine = cardShortcutMachine();
    for (const auto& c : pom2::megaAudioChoices(machine))
        shortcutMenuItem(c, machine, [this](const std::string& id) { requestCardShortcut(id); });
    for (int slot = 1; slot <= 7; ++slot) {
        if (machine.plan[slot] != "megaaudio") continue;
        const std::string label = "Inspect Mockingboard in " + slotWord(slot);
        if (ImGui::MenuItem(label.c_str())) {
            mockingboardPanelSlot_ = slot;
            show(pom2::PanelId::Mockingboard) = true;
            ImGui::SetWindowFocus("Mockingboard (VIA + AY state)");
        }
    }
    ImGui::EndMenu();
}

void MainWindow::renderZ80CardMenu()
{
    if (!ImGui::BeginMenu(ICON_FA_MICROCHIP "  Z80 / CP/M cards")) return;

    const pom2::CardShortcutMachine m = cardShortcutMachine();
    auto request = [this](const std::string& id) { requestCardShortcut(id); };

    pom2::menuHeading("Slot cards");
    for (const auto& c : pom2::z80CardChoices(m)) shortcutMenuItem(c, m, request);

    pom2::menuHeading("Auxiliary slot");
    {
        // The Premium SoftCard //e — an AUXILIARY-slot card (the //e's 64 KB
        // aux RAM and 80 columns, with a Z80), so a setting and not a slot
        // choice. Moved here from Devices ▸ Accelerators & AUX slot on
        // 2026-11-28. Through SettingRebuild.h, as the Abstraction Levels row
        // for the same key: saving first and ignoring a refused rebuild left
        // the next launch plugging a card the user was told could not be
        // applied (bug hunt 2026-11-07).
        const std::string why = pom2::premiumSoftCardUnavailable(*m.cfg);
        bool psc = why.empty() && premiumSoftCardTicked();
        if (ImGui::MenuItem(ICON_FA_MEMORY "  Premium SoftCard //e (aux slot, CP/M)",
                            nullptr, &psc, why.empty()))
            applyFirmwareToggle("premium_softcard", psc ? "true" : "false");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            std::string tip =
                "Microsoft's Premium SoftCard //e in the auxiliary slot: the\n"
                "extended 80-column card's 64 KB, shared with a 6 MHz Z80 for\n"
                "CP/M. It holds the aux slot: no RamWorks beside it. Changing\n"
                "it rebuilds the machine. Boot its CP/M disk.";
            if (!why.empty()) tip += "\n\nNot on this machine: " + why + ".";
            ImGui::SetTooltip("%s", tip.c_str());
        }
    }

    const auto removals = pom2::z80CardRemovals(m);
    if (!removals.empty()) {
        ImGui::Separator();
        for (const auto& r : removals) {
            const std::string label = ICON_FA_EJECT "  Remove the " + r.label;
            if (ImGui::MenuItem(label.c_str(), slotWord(r.slot).c_str()))
                requestCardShortcutRemoval(r.slot);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Empties %s. The machine cold-boots, as with\n"
                                  "Slot Configuration's Apply.",
                                  slotWord(r.slot).c_str());
        }
    }
    // No Slot Configuration row here: Devices already opens with it, one
    // level up (owner, 2026-11-29).
    ImGui::EndMenu();
}

void MainWindow::renderCardShortcutConfirm()
{
    static const char* const kPopup = "Plug a card###cardShortcutConfirm";
    if (cardConfirm_.openRequested) {
        ImGui::OpenPopup(kPopup);
        cardConfirm_.openRequested = false;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;

    bool done = false;
    const int staged = stagedSlotChangeCount();
    // The modal lives across frames, and a session load (File, a drop, the
    // AI server's /session/load) or a profile switch can rebuild the machine
    // under it: the question is re-asked of the machine every frame, and
    // dropped when its answer would no longer be what the user is reading
    // (bug hunt 2026-11-29: a //e's UltraTerm went into a //c's DB-15 key).
    {
        const pom2::CardShortcutMachine now = cardShortcutMachine();
        const bool holds = cardConfirm_.removal
            ? pom2::cardShortcutRemovalStillHolds(now, cardConfirm_.removeSlot,
                                                  cardConfirm_.removeKey)
            : pom2::cardShortcutPlanStillHolds(cardConfirm_.choice.id,
                                               cardConfirm_.plan, now);
        if (!holds) {
            tapeStatusMessage = "The machine changed while the card question was open: "
                                "nothing was plugged or removed.";
            tapeStatusUntil = lastFrameTime + 6.0;
            cardConfirm_ = CardShortcutConfirm{};
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
    }
    if (cardConfirm_.removal) {
        const int s = cardConfirm_.removeSlot;
        const std::string key = (s >= 1 && s <= 7) ? slotCards[static_cast<std::size_t>(s)]
                                                   : std::string();
        ImGui::Text("Remove the %s from %s?", pom2::cardLabelForKey(key),
                    slotWord(s).c_str());
        ImGui::Spacing();
        if (ImGui::Button("Remove it")) {
            (void)unplugCardShortcut(s);
            done = true;
        }
    } else {
        const auto& c = cardConfirm_.choice;
        const auto& plan = cardConfirm_.plan;
        if (plan.step == pom2::CardShortcutStep::AskSlot) {
            ImGui::Text("The %s needs a slot, and every slot it can use", c.label.c_str());
            ImGui::TextUnformatted("on this machine holds a card. Which one does it replace?");
            ImGui::Spacing();
            for (const auto& opt : plan.options) {
                char label[160];
                std::snprintf(label, sizeof label, "%s: replace the %s##cardslot%d",
                              slotWord(opt.slot).c_str(),
                              pom2::cardLabelForKey(opt.occupant), opt.slot);
                if (ImGui::Button(label)) {
                    (void)plugCardShortcut(c, opt.slot);
                    done = true;
                    break;
                }
            }
        } else {
            ImGui::Text("Plug the %s into %s?", c.label.c_str(), slotWord(plan.slot).c_str());
            ImGui::Spacing();
            if (ImGui::Button("Plug it in")) {
                (void)plugCardShortcut(c, plan.slot);
                done = true;
            }
        }
    }
    ImGui::Spacing();
    ImGui::TextDisabled("The machine cold-boots, as with Slot Configuration's Apply:");
    ImGui::TextDisabled("RAM is wiped. Mounted media stays where its card still is.");
    if (staged > 0)
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(pom2::palette().accent),
                           "Slot Configuration has %d staged change%s: %s discarded.",
                           staged, staged == 1 ? "" : "s", staged == 1 ? "it is" : "they are");
    ImGui::Spacing();
    if (!done && (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)))
        done = true;
    if (done) {
        cardConfirm_ = CardShortcutConfirm{};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void MainWindow::forEachCardShortcutCommand(
    const std::function<void(const std::string&, const char*, const std::string&,
                             bool, bool)>& fn)
{
    const pom2::CardShortcutMachine m = cardShortcutMachine();
    auto row = [](const pom2::CardShortcut& c, const char* prefix) {
        std::string label = prefix + c.label;
        if (c.builtIn)                   label += " (built in)";
        else if (c.active)               label += " (" + slotWord(c.slot) + ")";
        else if (!c.unavailable.empty()) label += " (" + c.unavailable + ")";
        else if (c.slot > 0)             label += " -> " + slotWord(c.slot);
        else                             label += " (choose a slot)";
        return label;
    };
    for (const auto& c : pom2::graphicsCardChoices(m))
        fn("gfx." + c.id, "Graphics card", row(c, "Graphics card: "),
           c.unavailable.empty(), c.active);
    for (const auto& r : pom2::graphicsCardRemovals(m))
        fn("gfx.remove." + std::to_string(r.slot), "Graphics card",
           "Graphics card: remove the " + r.label + " (" + slotWord(r.slot) + ")",
           true, false);
    const bool own = pom2::planHasOwnPictureCard(m);
    const int sw = static_cast<int>(display->cardMonitor());
    fn("gfx.monitor.0", "Graphics card", "Card Monitor switch: the card's soft video switch",
       own, sw == 0);
    fn("gfx.monitor.1", "Graphics card", "Card Monitor switch: main screen shows the Apple",
       own, sw == 1);
    fn("gfx.monitor.2", "Graphics card", "Card Monitor switch: main screen shows the card",
       own, sw == 2);

    for (const auto& c : pom2::megaAudioChoices(m))
        fn("mega." + c.id, "MEGA Audio", row(c, "MEGA Audio: "), c.unavailable.empty(), c.active);

    // "Z80 / CP/M card:" in every label, so "z80", "cpm" and the card's
    // own name ("softcard", "applicard") all find it.
    for (const auto& c : pom2::z80CardChoices(m))
        fn("z80." + c.id, "Z80 / CP/M", row(c, "Z80 / CP/M card: "),
           c.unavailable.empty(), c.active);
    for (const auto& r : pom2::z80CardRemovals(m))
        fn("z80.remove." + std::to_string(r.slot), "Z80 / CP/M",
           "Z80 / CP/M card: remove the " + r.label + " (" + slotWord(r.slot) + ")",
           true, false);
    const std::string why = pom2::premiumSoftCardUnavailable(*m.cfg);
    fn("z80.premium", "Z80 / CP/M",
       why.empty() ? std::string("Z80 / CP/M card: Premium SoftCard //e (aux slot)")
                   : "Z80 / CP/M card: Premium SoftCard //e (" + why + ")",
       why.empty(), why.empty() && premiumSoftCardTicked());
}

bool MainWindow::runCardShortcutCommand(const std::string& id)
{
    const bool gfx = id.rfind("gfx.", 0) == 0;
    const bool z80 = id.rfind("z80.", 0) == 0;
    if (id.rfind("mega.", 0) == 0) {
        requestCardShortcut(id.substr(5));
        return true;
    }
    if (!gfx && !z80) return false;
    const std::string rest = id.substr(4);
    if (rest.rfind("remove.", 0) == 0) {
        requestCardShortcutRemoval(std::atoi(rest.c_str() + 7));
    } else if (gfx && rest.rfind("monitor.", 0) == 0) {
        setCardMonitorSwitch(std::atoi(rest.c_str() + 8));
    } else if (z80 && rest == "premium") {
        if (pom2::premiumSoftCardUnavailable(pom2::profileConfig(activeProfile)).empty())
            applyFirmwareToggle("premium_softcard",
                                premiumSoftCardTicked() ? "false" : "true");
    } else {
        requestCardShortcut(rest);
    }
    return true;
}
