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

#include "CardShortcuts_ImGui.h"
#include "IconsFontAwesome6.h"
#include "PersistentModal.h"
#include "Pom2Theme.h"
#include "SlotCardCatalog.h"
#include "imgui.h"
#include <cstdio>

namespace pom2::cardshortcuts {
namespace {
std::string slotWord(int slot)
{
    return "slot " + std::to_string(slot);
}

/// One shortcut as a menu row: the slot on the right, the reason it is
/// greyed or what a click will do in the tooltip.
bool shortcutMenuItem(const pom2::CardShortcut& c, const pom2::CardShortcutMachine& m)
{
    std::string hint;
    if (c.builtIn)                   hint = "built in";
    else if (c.active)               hint = slotWord(c.slot);
    else if (!c.unavailable.empty()) hint.clear();
    else if (c.slot > 0)             hint = "-> " + slotWord(c.slot);
    else                             hint = "choose a slot";
    if (ImGui::MenuItem(c.label.c_str(), hint.empty() ? nullptr : hint.c_str(),
                        c.active, c.unavailable.empty())) return true;
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) return false;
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
    return false;
}

Selection removalMenuItems(const std::vector<CardShortcutRemoval>& removals)
{
    if (removals.empty()) return std::nullopt;
    ImGui::Separator();
    Selection selected;
    for (const auto& r : removals) {
        ImGui::PushID(r.slot);
        const std::string label = ICON_FA_EJECT "  Remove the " + r.label;
        if (ImGui::MenuItem(label.c_str(), slotWord(r.slot).c_str())) selected = r;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Empties %s. The machine cold-boots, as with\n"
                              "Slot Configuration's Apply.", slotWord(r.slot).c_str());
        ImGui::PopID();
    }
    return selected;
}

}  // namespace

Selection drawGraphics(const CardShortcutMachine& m)
{
    for (const auto& c : graphicsCardChoices(m))
        if (shortcutMenuItem(c, m)) return c;
    return removalMenuItems(graphicsCardRemovals(m));
}

Selection drawMegaAudio(const CardShortcutMachine& m)
{
    for (const auto& c : megaAudioChoices(m))
        if (shortcutMenuItem(c, m)) return c;
    for (int slot = 1; slot <= 7; ++slot) {
        if (m.plan[slot] != "megaaudio") continue;
        const std::string label = "Inspect Mockingboard in " + slotWord(slot);
        if (ImGui::MenuItem(label.c_str())) return InspectMegaAudio{slot};
    }
    return std::nullopt;
}

Selection drawZ80(const CardShortcutMachine& m, bool premium)
{
    menuHeading("Slot cards");
    for (const auto& c : z80CardChoices(m))
        if (shortcutMenuItem(c, m)) return c;

    menuHeading("Auxiliary slot");
    {
        const std::string why = pom2::premiumSoftCardUnavailable(*m.cfg);
        bool psc = why.empty() && premium;
        // The toggle rebuilds the machine, which reseeds Slot Configuration's
        // draft: greyed while edits are staged there, as the MEGA Audio rows.
        const bool staged = m.stagedSlotChanges > 0;
        if (ImGui::MenuItem(ICON_FA_MEMORY "  Premium SoftCard //e (aux slot, CP/M)",
                            nullptr, &psc, why.empty() && !staged))
            return PremiumSoftCardToggle{};
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            std::string tip =
                "Microsoft's Premium SoftCard //e in the auxiliary slot: the\n"
                "extended 80-column card's 64 KB, shared with a 6 MHz Z80 for\n"
                "CP/M. It holds the aux slot: no RamWorks beside it. Changing\n"
                "it rebuilds the machine. Boot its CP/M disk.";
            if (!why.empty()) tip += "\n\nNot on this machine: " + why + ".";
            else if (staged) tip += "\n\nApply or discard Slot Configuration's staged changes first.";
            ImGui::SetTooltip("%s", tip.c_str());
        }
    }
    return removalMenuItems(z80CardRemovals(m));
}

Decision drawConfirm(const CardShortcutConfirm& question, const CardShortcutMachine& now)
{
    static const char* const kPopup = "Plug a card###cardShortcutConfirm";
    keepModalRequested(kPopup, question.pending());
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return {Answer::Pending};

    // Session loads and profile changes can invalidate a pending slot choice.
    if (!question.stillHolds(now)) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return {Answer::Stale};
    }

    Decision result{Answer::Pending};
    if (question.removal()) {
        const int s = question.removeSlot;
        ImGui::Text("Remove the %s from %s?", cardLabelForKey(question.removeKey), slotWord(s).c_str());
        ImGui::Spacing();
        if (ImGui::Button("Remove it")) result = {Answer::Accepted, s};
    } else {
        const auto& c = question.choice;
        const auto& plan = question.plan;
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
                    result = {Answer::Accepted, opt.slot};
                    break;
                }
            }
        } else {
            ImGui::Text("Plug the %s into %s?", c.label.c_str(), slotWord(plan.slot).c_str());
            ImGui::Spacing();
            if (ImGui::Button("Plug it in")) result = {Answer::Accepted, plan.slot};
        }
    }
    const int staged = now.stagedSlotChanges;
    ImGui::Spacing();
    ImGui::TextDisabled("The machine cold-boots, as with Slot Configuration's Apply:");
    ImGui::TextDisabled("RAM is wiped. Mounted media stays where its card still is.");
    if (staged > 0)
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(pom2::palette().accent),
                           "Slot Configuration has %d staged change%s: %s discarded.",
                           staged, staged == 1 ? "" : "s", staged == 1 ? "it is" : "they are");
    ImGui::Spacing();
    if (result.answer == Answer::Pending &&
        (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)))
        result.answer = Answer::Cancelled;
    if (result.answer != Answer::Pending) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return result;
}
} // namespace pom2::cardshortcuts
