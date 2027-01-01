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

#include "CardShortcutMenu.h"

#include "LeChatMauveCard.h"
#include "SlotCardCatalog.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace pom2 {

namespace {

using Variant = LeChatMauveCard::Variant;

const std::string& planAt(const CardShortcutMachine& m, int slot)
{
    return m.plan[static_cast<std::size_t>(slot)];
}

/// The model the plugged (or next plugged) Chat Mauve is: the DB-15 of a
/// //c-class machine fixes it (`plugChatMauve`), elsewhere the saved
/// `chatmauve_variant`, the Féline when unset or unreadable.
std::string effectiveChatMauveVariant(const CardShortcutMachine& m)
{
    if (m.cfg->noPhysicalSlots) return LeChatMauveCard::variantKey(Variant::IIcAdapter);
    Variant v = Variant::Feline;
    if (!LeChatMauveCard::parseVariant(m.chatMauveVariant, v)) v = Variant::Feline;
    // A plugged card runs the model its slot allows (an RVB Graph kept in
    // the settings runs as the Féline in slot 3): tick THAT one. With the
    // saved model ticked, a click on "Féline" would be a switch and
    // overwrite the kept setting.
    for (int s = 1; s <= 7; ++s)
        if (planAt(m, s) == "chatmauve") { v = LeChatMauveCard::variantForSlot(v, s); break; }
    return LeChatMauveCard::variantKey(v);
}

/// The first slot holding `cardKey` in the plan, or -1.
int slotOf(const CardShortcutMachine& m, const std::string& cardKey)
{
    for (int s = 1; s <= 7; ++s)
        if (planAt(m, s) == cardKey) return s;
    return -1;
}

bool profileShipsChatMauve(const ProfileConfig& cfg)
{
    for (int s = 1; s <= 7; ++s) {
        const auto& b = cfg.builtInSlots[static_cast<std::size_t>(s)];
        if (b.has_value() && b->cardKey == "chatmauve") return true;
    }
    return false;
}

std::string chatMauveLabel(Variant v)
{
    // The Video-7 is not a Chat Mauve product; POM2 models it on the same
    // card because the decoders share everything but their rules.
    if (v == Variant::Video7) return LeChatMauveCard::variantLabel(v);
    return std::string("Le Chat Mauve ") + LeChatMauveCard::variantLabel(v);
}

const char* chatMauveTooltip(Variant v)
{
    switch (v) {
    case Variant::Feline:
        return "Le Chat Mauve Feline: the French Peritel RGB card for the //e.\n"
               "Mixed double hi-res (Extasie, Arlequin), 140 / 560-dot colour\n"
               "and monochrome modes. Seen on the RGB monitor.";
    case Variant::IIcAdapter:
        return "Apple's Adaptateur //c on the //c's DB-15 video connector:\n"
               "Peritel RGB out of a //c, decoding like a Feline.";
    case Variant::Eve:
        return "Le Chat Mauve Eve: the Feline's sibling with eight switches at\n"
               "$C0B0-$C0BF, colour text (TXT16) and the CP280 / COL280 modes,\n"
               "but NO mixed double hi-res mode.";
    case Variant::Video7:
        return "Video-7 AppleColor RGB (the Apple Extended 80-Column RGB card,\n"
               "US): 160-wide chunky graphics, foreground/background colour\n"
               "text. Seen on the RGB monitor.";
    case Variant::RvbGraph:
        return "Le Chat Mauve RVB Graph for the ][ / ][+ (slot 7 only):\n"
               "whole-screen text colour, the HGR colour registers C0-C3 /\n"
               "B0-B3, dotted or continuous colour lines.";
    }
    return "";
}

bool chatMauveMadeFor(Variant v, const ProfileConfig& cfg)
{
    switch (v) {
    case Variant::Feline:
    case Variant::Eve:
    case Variant::Video7:     return cfg.iieMode && !cfg.noPhysicalSlots;
    case Variant::RvbGraph:   return !cfg.iieMode;
    case Variant::IIcAdapter: return cfg.noPhysicalSlots;
    }
    return false;
}

void finish(CardShortcut& c, const CardShortcutMachine& m)
{
    const int cur = slotOf(m, c.cardKey);
    c.active = cur > 0 &&
               (c.cardKey != "chatmauve" || effectiveChatMauveVariant(m) == c.variant);
    if (c.active) { c.slot = cur; return; }
    const CardShortcutPlan p = planCardShortcut(c, m);
    // A refusal the card's own rules did not already give (a slot-bound
    // model on a card plugged elsewhere): greyed with it, like the others.
    if (p.step == CardShortcutStep::Refused && c.unavailable.empty())
        c.unavailable = p.reason;
    c.slot = (p.step == CardShortcutStep::Plug || p.step == CardShortcutStep::SwitchModel)
                 ? p.slot : -1;
}

/// A slot card with no special status: label from the catalog.
CardShortcut slotCard(const CardShortcutMachine& m, const char* key, int home,
                      std::vector<int> allowed, CardPicture picture, const char* tip)
{
    CardShortcut c;
    c.cardKey      = key;
    c.id           = key;
    c.label        = cardLabelForKey(key);
    c.tooltip      = tip;
    c.picture      = picture;
    c.homeSlot     = home;
    c.allowedSlots = std::move(allowed);
    // A //c-class machine has no expansion bus: its forced INTCXROM masks
    // slot ROM entirely (the Slot Config picker's reason).
    if (m.cfg->noPhysicalSlots) c.unavailable = "no expansion slot on this machine";
    return c;
}

std::vector<CardShortcutRemoval> removals(const CardShortcutMachine& m,
                                          bool (*isKey)(std::string_view))
{
    std::vector<CardShortcutRemoval> out;
    if (!m.cfg) return out;
    for (int s = 1; s <= 7; ++s) {
        const std::string& key = planAt(m, s);
        if (!isKey(key)) continue;
        if (m.cfg->builtInSlots[static_cast<std::size_t>(s)].has_value()) continue;
        CardShortcutRemoval r;
        r.slot = s;
        r.cardKey = key;
        if (key == "chatmauve") {
            Variant v = Variant::Feline;
            (void)LeChatMauveCard::parseVariant(effectiveChatMauveVariant(m), v);
            r.label = chatMauveLabel(v);
        } else {
            r.label = cardLabelForKey(key);
        }
        out.push_back(std::move(r));
    }
    return out;
}

}  // namespace

bool isGraphicsCardKey(std::string_view cardKey)
{
    return cardKey == "chatmauve" || cardKey == "videoterm" ||
           cardKey == "ultraterm" || cardKey == "vidhd" || cardKey == "ezcolor";
}

bool isZ80CardKey(std::string_view cardKey)
{
    return cardKey == "softcard" || cardKey == "alscpm" ||
           cardKey == "softcard2" || cardKey == "applicard";
}

std::vector<int> cardShortcutSlots(const CardShortcut& c, const CardShortcutMachine& m)
{
    std::vector<int> out;
    const ProfileConfig& cfg = *m.cfg;
    // A //c has no slot at all: the Chat Mauve rides its DB-15, which POM2
    // keeps on slot 7 under its own key (`iic_rgb_adapter`); nothing else
    // goes anywhere.
    if (cfg.noPhysicalSlots) {
        if (c.cardKey == "chatmauve" && !cfg.builtInSlots[7].has_value())
            out.push_back(7);
        return out;
    }
    auto usable = [&](int s) {
        if (s < 1 || s > 7) return false;
        if (cfg.builtInSlots[static_cast<std::size_t>(s)].has_value()) return false;
        // On a //e the motherboard owns $C300-$C3FF (SLOTC3ROM off at reset)
        // and Slot Configuration flags any card but a printer there in red;
        // the shortcut never proposes what the full view warns against.
        if (cfg.iieMode && s == 3) return false;
        if (!c.allowedSlots.empty() &&
            std::find(c.allowedSlots.begin(), c.allowedSlots.end(), s) ==
                c.allowedSlots.end())
            return false;
        return true;
    };
    if (usable(c.homeSlot)) out.push_back(c.homeSlot);
    for (int s = 7; s >= 1; --s)
        if (s != c.homeSlot && usable(s)) out.push_back(s);
    return out;
}

std::vector<CardShortcut> graphicsCardChoices(const CardShortcutMachine& m)
{
    std::vector<CardShortcut> out;
    if (!m.cfg) return out;
    const ProfileConfig& cfg = *m.cfg;

    // ── Le Chat Mauve: one catalog key, five models ──────────────────────
    // A //c's DB-15 takes the Adaptateur and nothing else (Slot Config:
    // "model: Adaptateur IIc — fixed by the DB-15 connector"), so the other
    // four are not offered there at all. Elsewhere every model is offered,
    // the ones made for this machine first.
    std::vector<CardShortcut> made, other;
    for (int i = 0; i < LeChatMauveCard::kVariantCount; ++i) {
        const auto v = static_cast<Variant>(i);
        if (cfg.noPhysicalSlots && v != Variant::IIcAdapter) continue;
        CardShortcut c;
        c.cardKey  = "chatmauve";
        c.variant  = LeChatMauveCard::variantKey(v);
        c.id       = "chatmauve." + c.variant;
        c.label    = chatMauveLabel(v);
        c.tooltip  = chatMauveTooltip(v);
        c.picture  = CardPicture::RgbMonitor;
        c.homeSlot = 7;
        // The RVB Graph is a slot-7 card (LeChatMauveCard.h, from its
        // manual: the colour registers are $C70F-$C73F); the //c adapter
        // is the DB-15, held on 7.
        if (cfg.noPhysicalSlots) c.allowedSlots = {7};
        else if (v == Variant::RvbGraph) c.allowedSlots = {LeChatMauveCard::kRvbGraphSlot};
        c.madeForMachine = chatMauveMadeFor(v, cfg);
        if (cfg.noPhysicalSlots && profileShipsChatMauve(cfg)) {
            c.builtIn = true;
            c.unavailable = std::string("built into the ") +
                            std::string(cfg.displayName) + " (its DB-15 adapter)";
        }
        (c.madeForMachine ? made : other).push_back(std::move(c));
    }
    for (auto& c : made)  out.push_back(std::move(c));
    for (auto& c : other) out.push_back(std::move(c));

    // ── Cards with a picture of their own ────────────────────────────────
    // The reasons are word for word the Slot Config picker's
    // `unavailableReason` and the drops in `SlotConfigurationCoordinator::
    // resolve`: the menu is a shortcut onto that state, not a second rule.
    CardShortcut vt = slotCard(m, "videoterm", 3, {3}, CardPicture::OwnPicture,
        "Videx Videoterm: 80 columns for the ][ / ][+, in slot 3 (PR#3) —\n"
        "its firmware programs the CRTC at slot 3's $C0B0/$C0B1. Its picture\n"
        "is its own: the Card Monitor, or the main screen while AN0 is on.");
    if (vt.unavailable.empty() && cfg.iieMode)
        vt.unavailable = "a ][ / ][+ card — this machine's 80 columns are built in";
    if (vt.unavailable.empty() && !m.videotermRoms)
        vt.unavailable = "ROM dumps missing (roms/videx_videoterm_v24_60hz.bin "
                         "or _50hz.bin + roms/videx_videoterm_char_normal.bin)";
    vt.madeForMachine = !cfg.iieMode;
    out.push_back(std::move(vt));

    CardShortcut ut = slotCard(m, "ultraterm", 3, {}, CardPicture::OwnPicture,
        "Videx UltraTerm: 80 to 160 columns and up to 48 lines, with its\n"
        "own video switch. Its picture is its own: the Card Monitor, or the\n"
        "main screen while the card's switch is on.");
    if (ut.unavailable.empty() && !m.ultratermRoms)
        ut.unavailable = "ROM dumps missing (roms/videx_ultraterm_*.bin, "
                         "firmware + character set)";
    out.push_back(std::move(ut));

    CardShortcut hd = slotCard(m, "vidhd", 0, {}, CardPicture::OwnPicture,
        "Blue Shift's VidHD: the Apple IIgs Super Hi-Res modes (320 and 640\n"
        "wide, 4096 colours) on a //e, read from its aux RAM. Its picture\n"
        "takes the main screen while Super Hi-Res is on.");
    if (hd.unavailable.empty() && !cfg.iieMode)
        hd.unavailable = "a //e card — Super Hi-Res is read from the //e's aux RAM";
    hd.madeForMachine = cfg.iieMode && !cfg.noPhysicalSlots;
    out.push_back(std::move(hd));

    // Home 4: where `--ezcolor` with no slot puts it (CliDispatcher).
    out.push_back(slotCard(m, "ezcolor", 4, {}, CardPicture::OwnPicture,
        "E-Z Color Graphics Interface (BYTE, August 1982): a TMS9918A with\n"
        "16 KB of VRAM, sprites, and its own video output — a second\n"
        "monitor beside the Apple's (the Card Monitor)."));

    for (auto& c : out) finish(c, m);
    return out;
}

std::vector<CardShortcut> megaAudioChoices(const CardShortcutMachine& m)
{
    if (!m.cfg) return {};
    std::vector<CardShortcut> choices = {
        slotCard(m, "megaaudio", 4, {}, CardPicture::None, "Mockingboard with the MEGA Audio FPGA timer timing."),
        slotCard(m, "megaaudio_sam", 0, {}, CardPicture::None, "S.A.M. speech and sample playback through four DACs."),
        slotCard(m, "alf", 0, {}, CardPicture::None, "Apple Music II synthesis with three SN76489 chips.")
    };
    for (auto& choice : choices) finish(choice, m);
    return choices;
}

std::vector<CardShortcut> z80CardChoices(const CardShortcutMachine& m)
{
    std::vector<CardShortcut> out;
    if (!m.cfg) return out;
    // Slot rules from SlotCardCatalog.h. The SoftCard is found by CP/M toggling
    // slot windows (any slot). ALS's software takes its card in slot 4 or 7
    // ([C] read off ALS's disks):
    // docs/dev/card-als-cpm.md § ALS "The CP/M Card".
    // CP/M 2.28B wants the SoftCard II in slot 4 (the catalog's note), booted there:
    // docs/dev/card-softcard2.md § Microsoft Z-80 SoftCard II.
    // Home 4 for the SoftCard and the Applicard is [F] a convention, not a
    // source: any slot serves them.
    out.push_back(slotCard(m, "softcard", 4, {}, CardPicture::None,
        "Microsoft SoftCard (1980): a Z80 that borrows the Apple's bus by\n"
        "DMA — the two CPUs take turns. Microsoft CP/M 2.2 finds it in any\n"
        "slot. No ROM."));
    out.push_back(slotCard(m, "alscpm", 4, {4, 7}, CardPicture::None,
        "Advanced Logic Systems' The CP/M Card: a 6 MHz Z80B with 64 KB of\n"
        "its own, CP/M Plus. ALS's software takes it in slot 4 or 7. No ROM."));
    out.push_back(slotCard(m, "softcard2", 4, {4}, CardPicture::None,
        "Microsoft SoftCard II: a 6 MHz Z80 on 64 KB of its own, meeting the\n"
        "6502 at a latch at $C0n0. Microsoft CP/M 2.28B expects it in\n"
        "slot 4. No ROM."));
    CardShortcut ap = slotCard(m, "applicard", 4, {}, CardPicture::None,
        "PCPI Applicard: a 6 MHz Z80 with 64 KB of its own and a 2 KB boot\n"
        "ROM; PCPI's CP/M 2.2 boots from it.");
    if (ap.unavailable.empty() && !m.applicardRom)
        ap.unavailable = "ROM dump missing (roms/applicard_v9.bin)";
    out.push_back(std::move(ap));
    for (auto& c : out) finish(c, m);
    return out;
}

std::string premiumSoftCardUnavailable(const ProfileConfig& cfg)
{
    if (cfg.noPhysicalSlots) return "the //c has no auxiliary slot";
    if (!cfg.iieMode) return "a //e auxiliary-slot card — a ][ / ][+ has no aux slot";
    return {};
}

const CardShortcut* findCardShortcut(const std::vector<CardShortcut>& choices,
                                     std::string_view id)
{
    for (const auto& c : choices)
        if (c.id == id) return &c;
    return nullptr;
}

CardShortcutPlan planCardShortcut(const CardShortcut& c, const CardShortcutMachine& m)
{
    CardShortcutPlan p;
    if (!m.cfg) { p.step = CardShortcutStep::Refused; p.reason = "no machine"; return p; }
    if (c.builtIn) {                       // shipped by the profile: nothing to choose
        p.slot = slotOf(m, c.cardKey);
        return p;
    }
    if (!c.unavailable.empty()) {
        p.step = CardShortcutStep::Refused;
        p.reason = c.unavailable;
        return p;
    }

    // Single-card shortcuts select the first instance. MegaAudioPlan
    // handles the two independently addressed Mockingboards together.
    const int cur = slotOf(m, c.cardKey);
    if (cur > 0) {
        p.slot = cur;
        if (c.cardKey == "chatmauve" && effectiveChatMauveVariant(m) != c.variant) {
            // A model bound to a slot (the RVB Graph: slot 7) does not become
            // the card in another one — its registers would sit in that
            // slot's windows, where none of its software looks. Moving the
            // card is Slot Configuration's job.
            if (!c.allowedSlots.empty() &&
                std::find(c.allowedSlots.begin(), c.allowedSlots.end(), cur) ==
                    c.allowedSlots.end()) {
                p.step = CardShortcutStep::Refused;
                p.reason = "the " + c.label + " works in " +
                           (c.allowedSlots.size() == 1
                                ? "slot " + std::to_string(c.allowedSlots.front()) + " only"
                                : std::string("other slots")) +
                           "; the RGB card is in slot " + std::to_string(cur) +
                           " (move it in Slot Configuration)";
                return p;
            }
            p.step = CardShortcutStep::SwitchModel;
        }
        return p;
    }

    const std::vector<int> slots = cardShortcutSlots(c, m);
    if (slots.empty()) {
        p.step = CardShortcutStep::Refused;
        p.reason = "no slot it can use on this machine";
        return p;
    }
    p.discardsStagedChanges = m.stagedSlotChanges > 0;
    for (int s : slots) {
        if (planAt(m, s).empty()) {
            p.step = CardShortcutStep::Plug;
            p.slot = s;
            return p;
        }
    }
    // Nothing free: say which cards are in the way and let the user choose.
    // Never evicts on its own.
    p.step = CardShortcutStep::AskSlot;
    for (int s : slots) p.options.push_back({ s, planAt(m, s) });
    return p;
}

std::array<std::string, 8> cardShortcutDraft(const std::array<std::string, 8>& plan,
                                             int slot, const std::string& cardKey)
{
    std::array<std::string, 8> draft = plan;
    if (slot >= 1 && slot <= 7) draft[static_cast<std::size_t>(slot)] = cardKey;
    return draft;
}

std::vector<CardShortcutRemoval> graphicsCardRemovals(const CardShortcutMachine& m)
{
    return removals(m, &isGraphicsCardKey);
}

std::vector<CardShortcutRemoval> z80CardRemovals(const CardShortcutMachine& m)
{
    return removals(m, &isZ80CardKey);
}

bool planHasOwnPictureCard(const CardShortcutMachine& m)
{
    for (int s = 1; s <= 7; ++s) {
        const std::string& key = planAt(m, s);
        if (isGraphicsCardKey(key) && key != "chatmauve") return true;
    }
    return false;
}

bool cardShortcutPlanStillHolds(std::string_view id, const CardShortcutPlan& planAtOpen,
                                const CardShortcutMachine& now)
{
    if (!now.cfg) return false;
    std::vector<CardShortcut> all = graphicsCardChoices(now);
    for (auto& c : megaAudioChoices(now)) all.push_back(std::move(c));
    for (auto& c : z80CardChoices(now)) all.push_back(std::move(c));
    const CardShortcut* c = findCardShortcut(all, id);
    if (!c) return false;
    const CardShortcutPlan p = planCardShortcut(*c, now);
    if (p.step != planAtOpen.step || p.slot != planAtOpen.slot ||
        p.options.size() != planAtOpen.options.size())
        return false;
    for (std::size_t i = 0; i < p.options.size(); ++i)
        if (p.options[i].slot != planAtOpen.options[i].slot ||
            p.options[i].occupant != planAtOpen.options[i].occupant)
            return false;
    return true;
}

bool cardShortcutRemovalStillHolds(const CardShortcutMachine& now, int slot,
                                   std::string_view cardKey)
{
    if (!now.cfg || cardKey.empty()) return false;
    for (const auto& r : removals(now, isGraphicsCardKey(cardKey) ? &isGraphicsCardKey
                                                                  : &isZ80CardKey))
        if (r.slot == slot && r.cardKey == cardKey) return true;
    return false;
}

bool CardShortcutConfirm::stillHolds(const CardShortcutMachine& now) const
{
    if (removal()) return cardShortcutRemovalStillHolds(now, removeSlot, removeKey);
    return plan.needsConfirm() && cardShortcutPlanStillHolds(choice.id, plan, now);
}

bool rgbCardLeavesPlan(const std::array<std::string, 8>& before,
                       const std::array<std::string, 8>& after)
{
    auto has = [](const std::array<std::string, 8>& plan) {
        for (int s = 1; s <= 7; ++s)
            if (plan[static_cast<std::size_t>(s)] == "chatmauve") return true;
        return false;
    };
    return has(before) && !has(after);
}

}  // namespace pom2
