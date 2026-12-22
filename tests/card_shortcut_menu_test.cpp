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

// Display ▸ Graphics card and Devices ▸ Z80 / CP/M cards are shortcuts onto
// Slot Configuration's state (CardShortcutMenu.h). This pins their policy:
//   * what each machine is offered, and why a choice is greyed — the SAME
//     rules as the Slot Config picker and SlotConfigurationCoordinator::
//     resolve (checked against resolve itself: whatever the menu plugs, the
//     rebuilt plan keeps);
//   * which slot a click takes, and that a slot holding another card is
//     never taken without asking (AskSlot), nor a //e's dead slot 3, nor a
//     built-in;
//   * a model switch on a plugged Chat Mauve is live (SwitchModel);
//   * staged Slot Config edits make a plug ask first.

#include "cardshortcuts/CardShortcutMenu.h"
#include "cardshortcuts/MegaAudioPlan.h"
#include "commandpalette/CardShortcutCommands.h"
#include "Settings.h"
#include "SlotConfigurationCoordinator.h"
#include "SystemProfile.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
void check(bool ok, const std::string& what)
{
    if (ok) { std::printf("  ok: %s\n", what.c_str()); return; }
    std::printf("FAIL: %s\n", what.c_str());
    ++g_failures;
}

using pom2::CardShortcut;
using pom2::CardShortcutMachine;
using pom2::CardShortcutStep;
using pom2::SystemProfile;

/// The fresh-install plan resolve() builds for `p`.
std::array<std::string, 8> defaultPlan(SystemProfile p)
{
    pom2::Settings s;
    s.setReadOnly(true);
    pom2::SlotConfigurationCoordinator coord;
    return coord.resolve(s, p);
}

CardShortcutMachine machine(SystemProfile p)
{
    CardShortcutMachine m;
    m.cfg = &pom2::profileConfig(p);
    m.plan = defaultPlan(p);
    return m;
}

const CardShortcut& find(const std::vector<CardShortcut>& v, const char* id)
{
    const CardShortcut* c = pom2::findCardShortcut(v, id);
    if (!c) {
        std::printf("FAIL: no choice %s\n", id);
        ++g_failures;
        static CardShortcut none;
        return none;
    }
    return *c;
}

std::vector<int> optionSlots(const pom2::CardShortcutPlan& p)
{
    std::vector<int> out;
    for (const auto& o : p.options) out.push_back(o.slot);
    return out;
}

void testIIeDefault()
{
    std::printf("//e Enhanced PAL, fresh-install slots\n");
    const CardShortcutMachine m = machine(SystemProfile::AppleIIePAL);
    const auto g = pom2::graphicsCardChoices(m);

    // The models made for a //e first, in the card's own order; the ][+'s
    // RVB Graph and the //c adapter after them, under "Other models".
    std::vector<std::string> ids;
    for (const auto& c : g) ids.push_back(c.id);
    check(ids.size() >= 5 && ids[0] == "chatmauve.feline" && ids[1] == "chatmauve.eve" &&
          ids[2] == "chatmauve.video7",
          "//e: Feline, Eve, Video-7 lead the list");
    check(!find(g, "chatmauve.rvb").madeForMachine && !find(g, "chatmauve.iic").madeForMachine,
          "//e: RVB Graph and the //c adapter are 'other models'");

    const CardShortcut& feline = find(g, "chatmauve.feline");
    check(feline.active && feline.slot == 7, "the default Chat Mauve is the Feline in slot 7");
    const CardShortcut& v7 = find(g, "chatmauve.video7");
    check(!v7.active, "Video-7 is not active");
    const auto pv7 = pom2::planCardShortcut(v7, m);
    check(pv7.step == CardShortcutStep::SwitchModel && pv7.slot == 7,
          "Video-7 on a plugged Chat Mauve = live model switch in slot 7");
    check(feline.label.find("Feline") != std::string::npos &&
          v7.label.find("Video-7") != std::string::npos,
          "labels are ASCII-searchable (palette: 'feline', 'video7')");

    const CardShortcut& vt = find(g, "videoterm");
    check(!vt.unavailable.empty() &&
          vt.unavailable.find("built in") != std::string::npos,
          "//e: the Videoterm is greyed — 80 columns built in");
    check(pom2::planCardShortcut(vt, m).step == CardShortcutStep::Refused,
          "//e: a Videoterm click is refused");

    // The default //e map leaves only slot 3 free, and a //e's slot 3 is the
    // motherboard's: the VidHD must ASK, and never offer slot 3.
    const CardShortcut& hd = find(g, "vidhd");
    check(hd.unavailable.empty(), "//e: the VidHD is offered");
    const auto php = pom2::planCardShortcut(hd, m);
    check(php.step == CardShortcutStep::AskSlot && php.needsConfirm(),
          "//e default map: the VidHD asks which card to replace");
    const auto hs = optionSlots(php);
    check(std::find(hs.begin(), hs.end(), 3) == hs.end(), "slot 3 is never offered on a //e");
    check(hs == std::vector<int>({7, 6, 5, 4, 2, 1}), "every other slot, 7 down to 1");
    check(hd.slot == -1, "the menu row says 'choose a slot'");

    const auto pez = pom2::planCardShortcut(find(g, "ezcolor"), m);
    check(pez.step == CardShortcutStep::AskSlot && !pez.options.empty() &&
          pez.options.front().slot == 4 && pez.options.front().occupant == "mouseaw",
          "E-Z Color asks, home slot 4 first, naming the mouse in it");

    // A free slot: plugged straight in, no question.
    CardShortcutMachine freed = m;
    freed.plan[1].clear();
    const auto pfree = pom2::planCardShortcut(find(pom2::graphicsCardChoices(freed), "vidhd"), freed);
    check(pfree.step == CardShortcutStep::Plug && pfree.slot == 1 && !pfree.needsConfirm(),
          "a free slot 1: the VidHD plugs there without asking");
    // …unless Slot Configuration holds staged edits the rebuild would discard.
    freed.stagedSlotChanges = 2;
    const auto pstaged = pom2::planCardShortcut(find(pom2::graphicsCardChoices(freed), "vidhd"), freed);
    check(pstaged.step == CardShortcutStep::Plug && pstaged.discardsStagedChanges &&
          pstaged.needsConfirm(),
          "staged Slot Config edits: the plug asks first");

    const auto rem = pom2::graphicsCardRemovals(m);
    check(rem.size() == 1 && rem[0].slot == 7 && rem[0].cardKey == "chatmauve" &&
          rem[0].label.find("Feline") != std::string::npos,
          "the plugged Chat Mauve can be removed, under its model's name");

    // The model follows the saved setting.
    CardShortcutMachine eve = m;
    eve.chatMauveVariant = "eve";
    const auto ge = pom2::graphicsCardChoices(eve);
    check(find(ge, "chatmauve.eve").active && !find(ge, "chatmauve.feline").active,
          "chatmauve_variant=eve: the Eve is ticked, not the Feline");
}

void testIIPlus()
{
    std::printf("][+, fresh-install slots\n");
    CardShortcutMachine m = machine(SystemProfile::AppleIIPlus);
    auto g = pom2::graphicsCardChoices(m);
    check(g.front().id == "chatmauve.rvb", "][+: the RVB Graph leads");
    check(!find(g, "chatmauve.feline").madeForMachine, "][+: the Feline is an 'other model'");
    check(find(g, "vidhd").unavailable.find("//e card") != std::string::npos,
          "][+: the VidHD is greyed — a //e card");

    const CardShortcut& vt = find(g, "videoterm");
    check(vt.unavailable.empty() && vt.slot == 3, "][+: the Videoterm goes to the free slot 3");
    CardShortcutMachine noRom = m;
    noRom.videotermRoms = false;
    check(!find(pom2::graphicsCardChoices(noRom), "videoterm").unavailable.empty(),
          "][+ without the Videoterm dumps: greyed with the ROM reason");

    // Slot-bound: the Videoterm takes slot 3 or nothing.
    CardShortcutMachine busy = m;
    busy.plan[3] = "ultraterm";
    const auto pb = pom2::planCardShortcut(find(pom2::graphicsCardChoices(busy), "videoterm"), busy);
    check(pb.step == CardShortcutStep::AskSlot && optionSlots(pb) == std::vector<int>({3}) &&
          pb.options[0].occupant == "ultraterm",
          "slot 3 holds an UltraTerm: the Videoterm asks to replace it, nothing else");

    // The RVB Graph is a slot-7 card.
    CardShortcutMachine noRgb = m;
    noRgb.plan[7] = "fujinet";
    const auto pr = pom2::planCardShortcut(find(pom2::graphicsCardChoices(noRgb), "chatmauve.rvb"), noRgb);
    check(pr.step == CardShortcutStep::AskSlot && optionSlots(pr) == std::vector<int>({7}),
          "the RVB Graph asks for slot 7 only, even with slot 3 free");

    // Bug hunt 2026-11-29: a Chat Mauve already plugged OUTSIDE slot 7 was
    // switched live to an RVB Graph there — a slot-7 card whose colour
    // registers ($C70F-$C73F) and control register ($C0F0+) then sat in
    // another slot's windows, where no RVB Graph software looks. The model
    // switch honours the model's slots: refused, greyed, saying why.
    CardShortcutMachine in6 = m;
    in6.plan[7].clear();
    in6.plan[6] = "chatmauve";
    const auto g6 = pom2::graphicsCardChoices(in6);
    const CardShortcut& rvb6 = find(g6, "chatmauve.rvb");
    const auto p6 = pom2::planCardShortcut(rvb6, in6);
    check(p6.step == CardShortcutStep::Refused &&
              p6.reason.find("slot 7") != std::string::npos,
          "a Chat Mauve in slot 6: the RVB Graph switch is refused (slot 7 only)");
    check(!rvb6.unavailable.empty() && !rvb6.active,
          "…and the menu row is greyed with that reason");
    check(pom2::planCardShortcut(find(g6, "chatmauve.video7"), in6).step ==
              CardShortcutStep::SwitchModel,
          "a model with no slot rule still switches live in slot 6");
}

void testIIc()
{
    std::printf("//c and //c PAL\n");
    CardShortcutMachine m = machine(SystemProfile::AppleIIc);
    auto g = pom2::graphicsCardChoices(m);
    int rgb = 0;
    for (const auto& c : g) if (c.cardKey == "chatmauve") ++rgb;
    check(rgb == 1 && find(g, "chatmauve.iic").madeForMachine,
          "//c: one RGB choice, the DB-15 adapter");
    for (const char* id : {"videoterm", "ultraterm", "vidhd", "ezcolor"})
        check(find(g, id).unavailable == "no expansion slot on this machine",
              std::string("//c: ") + id + " greyed — no slot");
    const auto pa = pom2::planCardShortcut(find(g, "chatmauve.iic"), m);
    check(pa.step == CardShortcutStep::Plug && pa.slot == 7,
          "//c: the adapter plugs on the DB-15 (slot 7)");
    m.plan[7] = "chatmauve";
    check(find(pom2::graphicsCardChoices(m), "chatmauve.iic").active,
          "//c with the adapter: ticked");
    check(pom2::graphicsCardRemovals(m).size() == 1, "//c: the adapter can be removed");

    const CardShortcutMachine pal = machine(SystemProfile::AppleIIcPAL);
    const auto gp = pom2::graphicsCardChoices(pal);
    const CardShortcut& built = find(gp, "chatmauve.iic");
    check(built.builtIn && built.active && !built.unavailable.empty(),
          "//c PAL: the adapter is built in, ticked and greyed");
    check(pom2::planCardShortcut(built, pal).step == CardShortcutStep::Nothing,
          "//c PAL: clicking it changes nothing");
    check(pom2::graphicsCardRemovals(pal).empty(), "//c PAL: a built-in cannot be removed");

    for (const auto& c : pom2::z80CardChoices(m))
        check(!c.unavailable.empty(), "//c: Z80 card " + c.id + " greyed");
    check(!pom2::premiumSoftCardUnavailable(*m.cfg).empty(),
          "//c: no Premium SoftCard (no aux slot)");
}

void testZ80()
{
    std::printf("Z80 / CP/M cards\n");
    CardShortcutMachine m = machine(SystemProfile::AppleIIe);
    auto z = pom2::z80CardChoices(m);
    std::vector<std::string> ids;
    for (const auto& c : z) ids.push_back(c.id);
    check(ids == std::vector<std::string>({"softcard", "alscpm", "softcard2", "applicard"}),
          "the four Z80 slot cards, in catalog order");

    const auto ps = pom2::planCardShortcut(find(z, "softcard"), m);
    check(ps.step == CardShortcutStep::AskSlot && ps.options.front().slot == 4,
          "//e default map: the SoftCard asks, slot 4 first");
    const auto pa = pom2::planCardShortcut(find(z, "alscpm"), m);
    check(optionSlots(pa) == std::vector<int>({4, 7}), "the ALS card: slot 4 or 7 only");
    const auto p2 = pom2::planCardShortcut(find(z, "softcard2"), m);
    check(optionSlots(p2) == std::vector<int>({4}), "the SoftCard II: slot 4 only");

    CardShortcutMachine noRom = m;
    noRom.applicardRom = false;
    check(find(pom2::z80CardChoices(noRom), "applicard").unavailable.find("applicard_v9.bin") !=
              std::string::npos,
          "no roms/applicard_v9.bin: the Applicard is greyed, naming it");

    CardShortcutMachine with = m;
    with.plan[4] = "softcard2";
    const auto zw = pom2::z80CardChoices(with);
    check(find(zw, "softcard2").active && find(zw, "softcard2").slot == 4,
          "a SoftCard II in slot 4 is ticked");
    const auto rem = pom2::z80CardRemovals(with);
    check(rem.size() == 1 && rem[0].slot == 4, "…and removable");
    check(pom2::graphicsCardRemovals(with).size() == 1,
          "the graphics list does not offer to remove a Z80 card");

    const CardShortcutMachine plus = machine(SystemProfile::AppleIIPlus);
    const auto pp = pom2::planCardShortcut(find(pom2::z80CardChoices(plus), "softcard"), plus);
    check(pp.step == CardShortcutStep::Plug && pp.slot == 3,
          "][+: slot 3 is a real slot — the SoftCard plugs there");
    check(!pom2::premiumSoftCardUnavailable(pom2::profileConfig(SystemProfile::AppleIIPlus)).empty(),
          "][+: no Premium SoftCard (no aux slot)");
    check(pom2::premiumSoftCardUnavailable(pom2::profileConfig(SystemProfile::AppleIIe)).empty(),
          "//e: the Premium SoftCard is offered");
}

/// Whatever the menu would plug, the rebuild keeps: write the slot key the
/// Apply path writes, resolve, and the card is in the plan where it was put.
void testAgreesWithResolve()
{
    std::printf("every offered plug survives SlotConfigurationCoordinator::resolve\n");
    for (SystemProfile p : pom2::allProfiles()) {
        CardShortcutMachine m = machine(p);
        // Empty every user slot so each card has somewhere to go.
        for (int s = 1; s <= 7; ++s)
            if (!m.cfg->builtInSlots[static_cast<std::size_t>(s)].has_value())
                m.plan[static_cast<std::size_t>(s)].clear();
        std::vector<CardShortcut> all = pom2::graphicsCardChoices(m);
        for (auto& c : pom2::z80CardChoices(m)) all.push_back(c);
        for (auto& c : pom2::megaAudioChoices(m)) all.push_back(c);
        for (const auto& c : all) {
            const auto plan = pom2::planCardShortcut(c, m);
            if (plan.step != CardShortcutStep::Plug) continue;
            check(!m.cfg->builtInSlots[static_cast<std::size_t>(plan.slot)].has_value(),
                  std::string(m.cfg->displayName) + ": " + c.id + " never lands on a built-in");
            pom2::Settings s;
            s.setReadOnly(true);
            const auto draft = pom2::cardShortcutDraft(m.plan, plan.slot, c.cardKey);
            for (int k = 1; k <= 7; ++k)
                s.setString(pom2::slotCardSettingKey(*m.cfg, k),
                            draft[static_cast<std::size_t>(k)]);
            pom2::SlotConfigurationCoordinator coord;
            const auto& resolved = coord.resolve(s, p);
            check(resolved[static_cast<std::size_t>(plan.slot)] == c.cardKey,
                  std::string(m.cfg->displayName) + ": " + c.id + " in slot " +
                      std::to_string(plan.slot) + " survives resolve()");
        }
    }
}

void testDraft()
{
    std::array<std::string, 8> plan{};
    plan[2] = "mockingboard";
    const auto d = pom2::cardShortcutDraft(plan, 2, "ezcolor");
    check(d[2] == "ezcolor" && plan[2] == "mockingboard", "the draft is a copy with one slot changed");
    check(pom2::cardShortcutDraft(plan, 9, "x") == plan, "an out-of-range slot changes nothing");
    check(pom2::isGraphicsCardKey("chatmauve") && !pom2::isGraphicsCardKey("softcard") &&
          pom2::isZ80CardKey("applicard") && !pom2::isZ80CardKey("vidhd"),
          "the two families do not overlap");
}

/// Bug hunt 2026-11-29: the confirmation stays open across frames, and a
/// session load or a profile switch can rebuild the machine under it.
/// Acting on the plan made for the old machine wrote the old machine's card
/// into the new one's keys.
void testStaleConfirm()
{
    std::printf("an open confirmation is re-checked against the machine\n");
    const CardShortcutMachine e = machine(SystemProfile::AppleIIePAL);
    const auto ge = pom2::graphicsCardChoices(e);
    const auto ask = pom2::planCardShortcut(find(ge, "ultraterm"), e);
    check(ask.step == CardShortcutStep::AskSlot, "//e default map: the UltraTerm asks");
    check(pom2::cardShortcutPlanStillHolds("ultraterm", ask, e),
          "same machine: the question still holds");

    // The //c with its DB-15 adapter: slot 7 is the adapter's key, and the
    // UltraTerm has no slot at all.
    CardShortcutMachine c = machine(SystemProfile::AppleIIc);
    c.plan[7] = "chatmauve";
    check(!pom2::cardShortcutPlanStillHolds("ultraterm", ask, c),
          "a session / profile change to a //c: the //e question no longer holds");

    // Same profile, another card in the asked-about slot: the options moved.
    CardShortcutMachine e2 = e;
    e2.plan[7] = "fujinet";
    check(!pom2::cardShortcutPlanStillHolds("ultraterm", ask, e2),
          "slot 7 now holds another card: the question no longer holds");
    // Staged edits appearing or going are not a change of plan.
    CardShortcutMachine e3 = e;
    e3.stagedSlotChanges = 3;
    check(pom2::cardShortcutPlanStillHolds("ultraterm", ask, e3),
          "the staged-edit count alone does not void the question");
    check(!pom2::cardShortcutPlanStillHolds("nosuchcard", ask, e), "an unknown id never holds");

    check(pom2::cardShortcutRemovalStillHolds(e, 7, "chatmauve"),
          "//e: the Chat Mauve in slot 7 is still removable");
    check(!pom2::cardShortcutRemovalStillHolds(e2, 7, "chatmauve"),
          "slot 7 now holds another card: the removal no longer holds");
    check(!pom2::cardShortcutRemovalStillHolds(machine(SystemProfile::AppleIIcPAL), 7,
                                               "chatmauve"),
          "//c PAL: its built-in adapter is never removable");
    CardShortcutMachine z = e;
    z.plan[4] = "softcard";
    check(pom2::cardShortcutRemovalStillHolds(z, 4, "softcard"),
          "a Z80 card's removal holds while it is there");
}

/// Bug hunt 2026-11-29: the "which slot?" question could plug another card
/// OVER the Chat Mauve, and only the explicit removal gave the display its
/// pipeline back — the RGB monitor stayed on with no card behind it.
void testRgbCardLeaves()
{
    std::printf("the RGB card leaving the plan\n");
    std::array<std::string, 8> plan{};
    plan[7] = "chatmauve";
    plan[4] = "mouseaw";
    check(pom2::rgbCardLeavesPlan(plan, pom2::cardShortcutDraft(plan, 7, "")),
          "removed: it leaves");
    check(pom2::rgbCardLeavesPlan(plan, pom2::cardShortcutDraft(plan, 7, "ultraterm")),
          "replaced by the UltraTerm: it leaves too");
    check(!pom2::rgbCardLeavesPlan(plan, pom2::cardShortcutDraft(plan, 4, "ezcolor")),
          "another slot changed: it stays");
    std::array<std::string, 8> none{};
    check(!pom2::rgbCardLeavesPlan(none, pom2::cardShortcutDraft(none, 7, "vidhd")),
          "no RGB card before: nothing leaves");
}

void testMegaAudioPlan()
{
    auto m = machine(SystemProfile::AppleIIe);
    m.plan = {};
    auto full = pom2::planMegaAudio(m, true);
    check(full.available && full.add[4] == "megaaudio" && full.add[5] == "megaaudio" &&
          full.add[2] == "alf" && full.add[1] == "megaaudio_sam", "full MEGA Audio mapping");
    pom2::Settings settings;
    settings.setReadOnly(true);
    for (int s = 1; s <= 7; ++s)
        settings.setString(pom2::slotCardSettingKey(*m.cfg, s), full.add[s]);
    pom2::SlotConfigurationCoordinator coord;
    check(coord.resolve(settings, SystemProfile::AppleIIe) == full.add,
          "all four logical slots survive settings resolution");
    m.plan = full.add;
    check(!pom2::planMegaAudio(m, true).available, "repeat install is a no-op");
    m.plan[5] = "disk2";
    m.plan[7] = "hdv";
    auto pair = pom2::planMegaAudio(m, false);
    check(pair.available && pair.add[6] == "megaaudio" && pair.add[4].empty() &&
          pair.add[5].empty(), "add only the missing board around occupied slots");
    m.plan[6] = "disk2";
    check(!pom2::planMegaAudio(m, false).available, "never steal //e slot 3");
    m.plan[1].clear();
    check(!pom2::planMegaAudio(m, true).available &&
          pom2::planMegaAudio(m, true).add[1].empty(), "no partial installation");
    m.stagedSlotChanges = 1;
    check(!pom2::planMegaAudio(m, false).available, "protect staged slot changes");
    check(!pom2::planMegaAudio(machine(SystemProfile::AppleIIc), true).available, "no //c slots");
}

void testPaletteCommands()
{
    using pom2::enabledCardCommand;
    for (const auto profile : pom2::allProfiles()) {
        const auto m = machine(profile);
        const auto rows = pom2::cardShortcutCommands(m, 1, false);
        std::set<std::string> ids;
        bool valid = !rows.empty();
        for (const auto& row : rows) {
            valid &= ids.insert(row.id).second;
            valid &= enabledCardCommand(rows, row.id) == (row.enabled ? &row : nullptr);
            if (const auto* c = std::get_if<CardShortcut>(&row.action))
                valid &= row.checked == c->active && row.enabled == c->unavailable.empty();
        }
        check(valid, std::string(m.cfg->key) + ": unique palette ids, only enabled rows run");
    }

    auto m = machine(SystemProfile::AppleIIe);
    m.plan[4] = "softcard";
    m.plan[7] = "vidhd";
    const auto rows = pom2::cardShortcutCommands(m, 2, true);
    const auto* monitor = enabledCardCommand(rows, "gfx.monitor.2");
    check(monitor && monitor->checked && std::get<pom2::CardMonitorChoice>(monitor->action).position == 2,
          "monitor command carries the checked switch position");
    const auto* gfx = enabledCardCommand(rows, "gfx.remove.7");
    const auto* cpu = enabledCardCommand(rows, "z80.remove.4");
    check(gfx && cpu && std::get<pom2::CardShortcutRemoval>(gfx->action).cardKey == "vidhd" &&
          std::get<pom2::CardShortcutRemoval>(cpu->action).slot == 4,
          "removal actions keep the slot and occupant");
    const auto* audio = enabledCardCommand(rows, "mega.megaaudio");
    const auto* premium = enabledCardCommand(rows, "z80.premium");
    check(audio && std::get<CardShortcut>(audio->action).cardKey == "megaaudio" &&
          premium && premium->checked && std::holds_alternative<pom2::PremiumSoftCardToggle>(premium->action),
          "MEGA Audio and the aux-slot Premium SoftCard retain their command ids");
    for (const auto* bad : {"gfx.remove.4", "z80.remove.7", "gfx.remove.7junk", "z80.remove.04",
                            "gfx.monitor.", "gfx.monitor.x", "gfx.monitor.3", "gfx.softcard",
                            "mega.vidhd", "z80.megaaudio"})
        check(!enabledCardCommand(rows, bad), std::string("reject ") + bad);

    const auto compact = pom2::cardShortcutCommands(machine(SystemProfile::AppleIIcPAL), 2, true);
    check(!enabledCardCommand(compact, "gfx.remove.7") && !enabledCardCommand(compact, "gfx.monitor.2") &&
          !enabledCardCommand(compact, "z80.premium") && !enabledCardCommand(compact, "mega.megaaudio"),
          "//c PAL rejects stale //e commands and protects its built-in RGB adapter");

    // The Premium SoftCard toggle rebuilds the machine, which reseeds Slot
    // Configuration's draft: with edits staged there it is disabled, as the
    // MEGA Audio install is (planMegaAudio) — it discarded them without a
    // word until 2026-12-22. (A slot card's shortcut asks first instead:
    // planCardShortcut's discardsStagedChanges.)
    auto staged = machine(SystemProfile::AppleIIe);
    staged.stagedSlotChanges = 1;
    const auto stagedRows = pom2::cardShortcutCommands(staged, 0, false);
    check(!enabledCardCommand(stagedRows, "z80.premium") && !pom2::planMegaAudio(staged, true).available,
          "staged slot changes disable the Premium SoftCard toggle");
    staged.stagedSlotChanges = 0;
    check(enabledCardCommand(pom2::cardShortcutCommands(staged, 0, false), "z80.premium") != nullptr,
          "and nothing staged leaves it enabled");
}

}  // namespace

int main()
{
    testMegaAudioPlan();
    testPaletteCommands();
    testIIeDefault();
    testIIPlus();
    testIIc();
    testZ80();
    testAgreesWithResolve();
    testDraft();
    testStaleConfirm();
    testRgbCardLeaves();
    if (g_failures) {
        std::printf("card_shortcut_menu: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("card_shortcut_menu: all passed\n");
    return 0;
}
