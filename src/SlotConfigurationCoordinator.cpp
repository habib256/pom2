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

#include "SlotConfigurationCoordinator.h"

#include "CffaCard.h"
#include "Cffa3000Card.h"
#include "ClockCard.h"
#include "DiskIICard.h"
#include "EchoPlusCard.h"
#include "EchoPlusTMS5220Card.h"
#include "FourPlayCard.h"
#include "SnesMaxCard.h"
#include "FujiNetCard.h"
#include "AppleParallelCard.h"
#include "VidexVideotermCard.h"
#include "VidHDCard.h"
#include "GrapplerCard.h"
#include "GrapplerClassicCard.h"
#include "LeChatMauveCard.h"
#include "LironCard.h"
#include "Logger.h"
#include "Mockingboard.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "IIcMouse.h"
#include "PhasorCard.h"
#include "PrinterCard.h"
#include "ProDOSHardDiskCard.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SamCard.h"
#include "AlfMusicCard.h"
#include "PorteParoleCard.h"
#include "PassportMidiCard.h"
#include "SlinkyCard.h"
#include "SmartPortCard.h"
#include "SoftCardZ80.h"
#include "AlsCpmCard.h"
#include "SoftCardIICard.h"
#include "ApplicardCard.h"
#include "PremiumSoftCard.h"
#include "SaturnCard.h"
#include "Ccs7710Card.h"
#include "Dan2Card.h"
#include "scsi/AppleScsiCard.h"
#include "EzColorCard.h"
#include "VidexUltratermCard.h"
#include "SuperSerialCard.h"
#include "TranswarpCard.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "WorkstationCard.h"

#include <string_view>

namespace pom2 {

namespace {

constexpr std::array<std::string_view, 8> kDefaultCards{
    "",             // slot 0: Language Card is owned by Memory
    "grappler",     // slot 1: Grappler+ parallel printer
    "mockingboard", // slot 2: Mockingboard A/C — DIX & friends SCAN $C7→$C1
                    // for the 6522 (boot_unidisk.a `bdet`), so it does not
                    // need slot 4; hard-coded-MB titles must move it there.
    "",             // slot 3: IIe 80-column firmware is internal
    "mouseaw",      // slot 4: mouse — Apple's slot for it, and the one
                    // French mouse software hard-codes: Extasie calls the
                    // firmware entries at $C4xx by self-modified JSR with
                    // no scan (DET $75FA/$7639). In slot 2 its mouse is dead.
    "smartport35",  // slot 5: SmartPort 3.5"
    "diskii",       // slot 6: Disk II
    "chatmauve",    // slot 7: Le Chat Mauve RGB
};

std::string liveCardKey(const SlotPeripheral& peripheral)
{
    if (dynamic_cast<const DiskIICard*>(&peripheral)) return "diskii";
    if (dynamic_cast<const ProDOSHardDiskCard*>(&peripheral)) return "hdv";
    if (dynamic_cast<const pom2::CffaCard*>(&peripheral)) return "cffa";
    if (dynamic_cast<const pom2::Cffa3000Card*>(&peripheral)) return "cffa3";
    if (const auto* card = dynamic_cast<const pom2::SmartPortCard*>(&peripheral))
        return card->isSuperDriveMode() ? "superdrive" : "smartport35";
    if (dynamic_cast<const pom2::LironCard*>(&peripheral)) return "liron";
    if (dynamic_cast<const SuperSerialCard*>(&peripheral)) return "ssc";
    if (dynamic_cast<const PrinterCard*>(&peripheral)) return "printer";
    if (dynamic_cast<const GrapplerCard*>(&peripheral)) return "grappler";
    if (dynamic_cast<const GrapplerClassicCard*>(&peripheral)) return "grappler1";
    if (dynamic_cast<const AppleParallelCard*>(&peripheral)) return "pic";
    if (dynamic_cast<const VidexVideotermCard*>(&peripheral)) return "videoterm";
    if (dynamic_cast<const VidHDCard*>(&peripheral)) return "vidhd";
    if (dynamic_cast<const ClockCard*>(&peripheral)) return "clock";
    if (dynamic_cast<const SoftCardZ80*>(&peripheral)) return "softcard";
    if (dynamic_cast<const AlsCpmCard*>(&peripheral)) return "alscpm";
    if (dynamic_cast<const SoftCardIICard*>(&peripheral)) return "softcard2";
    if (dynamic_cast<const ApplicardCard*>(&peripheral)) return "applicard";
    if (dynamic_cast<const SaturnCard*>(&peripheral)) return "saturn";
    if (dynamic_cast<const Ccs7710Card*>(&peripheral)) return "ccs7710";
    if (dynamic_cast<const EzColorCard*>(&peripheral)) return "ezcolor";
    if (dynamic_cast<const scsi::AppleScsiCard*>(&peripheral)) return "scsi-revc";
    if (dynamic_cast<const Dan2Card*>(&peripheral)) return "dan2";
    if (dynamic_cast<const VidexUltratermCard*>(&peripheral)) return "ultraterm";
    if (dynamic_cast<const PremiumSoftCard*>(&peripheral)) return "premium_softcard";
    if (dynamic_cast<const LeChatMauveCard*>(&peripheral)) return "chatmauve";
    if (dynamic_cast<const MouseCard*>(&peripheral)) return "mouse";
    if (dynamic_cast<const IIcMouse*>(&peripheral)) return "iicmouse";
    if (dynamic_cast<const MouseCardAppleWin*>(&peripheral)) return "mouseaw";
    if (const auto* card = dynamic_cast<const MockingboardCard*>(&peripheral)) {
        switch (card->getVariant()) {
        case MockingboardCard::Variant::SoundI: return "mockingboard_i";
        case MockingboardCard::Variant::SoundII:   return "mockingboard_c";
        case MockingboardCard::Variant::MegaAudio: return "megaaudio";
        case MockingboardCard::Variant::AC:        break;
        }
        return "mockingboard";
    }
    if (dynamic_cast<const PhasorCard*>(&peripheral)) return "phasor";
    if (dynamic_cast<const EchoPlusCard*>(&peripheral)) return "echoplus";
    if (dynamic_cast<const EchoPlusTMS5220Card*>(&peripheral))
        return "echoplus_tms";
    if (dynamic_cast<const pom2::UthernetCard*>(&peripheral))
        return "uthernet";
    if (dynamic_cast<const pom2::UthernetIICard*>(&peripheral))
        return "uthernet2";
    if (dynamic_cast<const pom2::FujiNetCard*>(&peripheral)) return "fujinet";
    // The three that were missing until hunt #4 (#31g). A card the live
    // snapshot cannot name reads back as an EMPTY slot in every panel that
    // compares "plugged" against "planned", so Slot Config showed a pending
    // change that could never be applied away.
    if (dynamic_cast<const pom2::WorkstationCard*>(&peripheral))
        return "workstation";
    if (dynamic_cast<const pom2::FourPlayCard*>(&peripheral)) return "4play";
    if (dynamic_cast<const pom2::SnesMaxCard*>(&peripheral)) return "snesmax";
    if (dynamic_cast<const pom2::TranswarpCard*>(&peripheral))
        return "transwarp";
    if (dynamic_cast<const pom2::SlinkyCard*>(&peripheral)) return "slinky";
    if (const auto* sam = dynamic_cast<const pom2::SamCard*>(&peripheral))
        return sam->getVariant() == pom2::SamCard::Variant::MegaAudio ? "megaaudio_sam" : "sam";
    if (dynamic_cast<const pom2::AlfMusicCard*>(&peripheral)) return "alf";
    if (dynamic_cast<const pom2::PorteParoleCard*>(&peripheral))
        return "porteparole";
    if (dynamic_cast<const pom2::PassportMidiCard*>(&peripheral))
        return "passportmidi";
    return {};
}

} // namespace

bool SlotConfigurationCoordinator::isMultiInstance(
    const std::string& cardKey) noexcept
{
    // Storage cards: their media and settings models are per-slot.
    if (cardKey == "diskii" || cardKey == "cffa" || cardKey == "cffa3" ||
        cardKey == "smartport35" || cardKey == "superdrive" || cardKey == "liron")
        return true;
    // Sound cards, since 2026-09-12 (bug hunt #19). TRIBU — the Unreeeal
    // Superhero 3 tribute in the tracked corpus — is a TWO-CARD release:
    // `Sources/pts.a` is labelled "use 4 AY-3-8910 (2 MOCKINGBOARD
    // SLOT#4/SLOT#5)" and its player writes $C4xx and $C5xx in one
    // interleaved pass, panning A left, B centre, C right across the pair.
    // The dedup gate silently emptied the second slot (a log line, no UI
    // feedback), and since the card's own detection scan still found the
    // first one the demo RAN — playing half its voices. These cards carry no
    // media, and `AudioCoordinator::persist` already writes a per-slot
    // volume key for each live card, so nothing else stood in the way.
    // The MEGA Audio emulates TWO Mockingboards, each in a slot of its own
    // ([B] MEGA Audio User's Guide v0.01, p. 13): two POM2 cards.
    return cardKey == "mockingboard" || cardKey == "mockingboard_i" || cardKey == "mockingboard_c" ||
           cardKey == "megaaudio" ||
           cardKey == "phasor" || cardKey == "echoplus";
}

bool SlotConfigurationCoordinator::SlotKeyWrites::any() const noexcept
{
    for (bool w : written) if (w) return true;
    return false;
}

void SlotConfigurationCoordinator::SlotKeyWrites::undo(Settings& settings,
                                                       const ProfileConfig& cfg) const
{
    for (int s = 1; s <= 7; ++s) {
        const auto i = static_cast<std::size_t>(s);
        if (!written[i]) continue;
        settings.restore(slotCardSettingKey(cfg, s),
                         Settings::Saved{ wasPresent[i], was[i] });
    }
}

SlotConfigurationCoordinator::SlotKeyWrites
SlotConfigurationCoordinator::writeDraftKeys(Settings& settings,
                                             const ProfileConfig& cfg,
                                             const CardMap& draft,
                                             const CardMap* sessionBaseline) const
{
    SlotKeyWrites w;
    for (int s = 1; s <= 7; ++s) {
        const auto i = static_cast<std::size_t>(s);
        // In a session, a slot the user did not touch is the SESSION's
        // card, not a choice: its key keeps the user's own value.
        if (sessionBaseline && draft[i] == (*sessionBaseline)[i]) continue;
        // slotKeyShouldPersist also skips a slot resolve() emptied: Apply
        // used to write "" there, so a ][+ Videoterm was gone after any
        // Apply on a //e (bug hunt 2026-10-27).
        if (!slotKeyShouldPersist(cfg, s, draft[i],
                                  savedSlotCardKey(settings, cfg, s),
                                  dedupCleared(s)))
            continue;
        const std::string key = slotCardSettingKey(cfg, s);
        // `capture`, not getString: an undo has to put an ABSENT key back as
        // absent. Writing "" over one says "no card" where the file said
        // "use the default map", so a refused Apply on a fresh install
        // emptied every slot for good.
        const Settings::Saved before = settings.capture(key);
        w.wasPresent[i] = before.present;
        w.was[i]        = before.value;
        w.written[i]    = true;
        settings.setString(key, draft[i]);
    }
    return w;
}

std::string savedSlotCardKey(const Settings& settings,
                             const ProfileConfig& cfg, int slot)
{
    const std::string key = slotCardSettingKey(cfg, slot);
    if (settings.has(key)) return settings.getString(key, "");
    // See the header: an absent `iic_rgb_adapter` inherits the pre-split
    // `slot_7_card`, but only when it names the adapter AND the saved
    // configuration is a //c's — a //e's slot 7 (its fresh-install default
    // is the Chat Mauve) is not a //c DB-15 choice: a plain //c came up with
    // the adapter after any //e quit (bug hunt 2026-12-09).
    if (cfg.noPhysicalSlots && slot == 7 &&
        settings.getString("slot_7_card", "") == "chatmauve" &&
        profileConfig(profileFromKey(settings.getString("system_profile", ""))).noPhysicalSlots)
        return "chatmauve";
    return {};
}

void adoptIicMockingboardDefault(Settings& settings)
{
    if (settings.getBool("iic_4c_default_seen", false)) return;
    const std::string key = slotCardSettingKey(profileConfig(SystemProfile::AppleIIc), 3);
    if (settings.getString(key, "").empty()) settings.restore(key, {});
    settings.setBool("iic_4c_default_seen", true);
}

const SlotConfigurationCoordinator::CardMap&
SlotConfigurationCoordinator::resolve(const Settings& settings,
                                      SystemProfile profile)
{
    effectivePlan_.fill({});
    dedupCleared_.fill({});
    const auto& profileCfg = profileConfig(profile);
    for (int slot = 1; slot <= 7; ++slot) {
        // slotCardSettingKey: the //c's internal header is not the //e's
        // slot 3, and must not inherit its card.
        const std::string key = slotCardSettingKey(profileCfg, slot);
        const bool ownKey = key.rfind("slot_", 0) != 0;
        // A loaded session's Apply: the staged plan, not the user's keys.
        if (hasPlanOverride_) {
            effectivePlan_[slot] = planOverride_[slot];
            continue;
        }
        // A //c comes with the CPU-socket Mockingboard 4c (owner, 2026-12-18;
        // the browser since 2026-10-18): DIX and the other //c demos do not
        // start without one, and the card sleeps until a program writes to
        // $C400. Only a missing key gets it: an empty value is a removal.
        const bool iicHeader = profileCfg.noPhysicalSlots && slot == 3;
        effectivePlan_[slot] = settings.getString(
            key, iicHeader ? std::string("mockingboard") :
                 ownKey ? std::string() : std::string(kDefaultCards[slot]));
        // Carry-over for the //c adapter's own key: a state.cfg from before
        // the split kept a //c's adapter in the shared slot_7_card. The same
        // helper answers the persist guards, so a removal can be written.
        if (profileCfg.noPhysicalSlots && slot == 7 && !settings.has(key))
            effectivePlan_[slot] = savedSlotCardKey(settings, profileCfg, slot);
    }

    // Compatibility with the old clock checkbox. An explicit per-slot value
    // always wins; this branch is unreachable with today's slot-4 default:
    // with `slot_4_card` absent the plan holds `mouseaw`, never `clock`.
    if (!hasPlanOverride_ &&
        !settings.getBool("clock_card_enable", true) &&
        settings.getString("slot_4_card", "__missing__") == "__missing__" &&
        effectivePlan_[4] == "clock") {
        effectivePlan_[4].clear();
    }

    const auto& cfg = profileConfig(profile);
    bool builtinRgb = false;
    for (int slot = 1; slot <= 7; ++slot) {
        if (cfg.builtInSlots[slot].has_value() &&
            cfg.builtInSlots[slot]->cardKey == "chatmauve") {
            builtinRgb = true;
        }
    }

    for (int slot = 1; slot <= 7; ++slot) {
        if (cfg.builtInSlots[slot].has_value()) {
            const std::string& forced = cfg.builtInSlots[slot]->cardKey;
            if (effectivePlan_[slot] != forced) {
                log().debug("Slots",
                    "Slot " + std::to_string(slot) + " forced to '" +
                    forced + "' (built-in on " +
                    std::string(cfg.displayName) + "); user setting '" +
                    effectivePlan_[slot] + "' ignored");
                effectivePlan_[slot] = forced;
            }
            continue;
        }

        // The Videoterm is a ][ / ][+ card: a //e-class machine has its 80
        // columns on the motherboard and its $C300 page is internal. The
        // Slot Config picker refuses it there, but `slot_N_card` is one key
        // for every slotted profile, so a Videx plugged on a ][+ (or asked
        // for with `--slot 3=videoterm`) followed the user onto the //e,
        // where its $C0Bx decode cut Le Chat Mauve's Eve window
        // (`Memory::chatMauveBlockedBySlot3`) and any TEXT+AN0 program got
        // the card's unprogrammed black picture (bug hunt 2026-10-06).
        // Dropped from the plan, remembered like a de-dup drop so the
        // shutdown writer does not erase the ][+ key.
        if (cfg.iieMode && effectivePlan_[slot] == "videoterm") {
            log().info("Slots",
                "Slot " + std::to_string(slot) + " left empty on " +
                std::string(cfg.displayName) +
                " (the Videx Videoterm is a ][ / ][+ card; this machine's "
                "80 columns are built in); user setting kept");
            dedupCleared_[slot] = effectivePlan_[slot];
            effectivePlan_[slot].clear();
            continue;
        }

        // The VidHD is the //e's card: it reads its Super Hi-Res from the
        // //e's aux RAM, which a ][ / ][+ does not have (AppleWin mirrors the
        // paging switches into a card-side RAM there; POM2 does not), and a
        // //c-class machine has no slot to put it in. Dropped and
        // remembered the same way as the Videoterm above.
        if (effectivePlan_[slot] == "vidhd" &&
            (!cfg.iieMode || cfg.noPhysicalSlots)) {
            log().info("Slots",
                "Slot " + std::to_string(slot) + " left empty on " +
                std::string(cfg.displayName) +
                " (the VidHD reads Super Hi-Res from a //e's aux RAM; it "
                "needs a //e with expansion slots); user setting kept");
            dedupCleared_[slot] = effectivePlan_[slot];
            effectivePlan_[slot].clear();
            continue;
        }

        // The SuperDrive card: the factory builds it on a //e only
        // (superDriveFitsProfile, SystemProfile.h). A saved key on any other slotted machine used to reach the
        // factory, be refused there in silence, and leave Slot Config with a
        // staged change that never cleared and an Apply that cold-booted
        // every time (bug hunt 2026-11-01 round 4). Dropped and remembered.
        if (effectivePlan_[slot] == "superdrive" && !cfg.noPhysicalSlots &&
            !superDriveFitsProfile(profile)) {
            log().info("Slots",
                "Slot " + std::to_string(slot) + " left empty on " +
                std::string(cfg.displayName) +
                " (the Apple II 3.5 Disk Controller Card needs a //e); "
                "user setting kept");
            dedupCleared_[slot] = effectivePlan_[slot];
            effectivePlan_[slot].clear();
            continue;
        }

        if (!cfg.noPhysicalSlots || effectivePlan_[slot].empty()) continue;
        // Slot 7 only: the adapter is the rear DB-15, never the slot-3
        // expansion header (`slotKeyIsUserChoice` takes only a Mockingboard
        // there). A hand-edited `iic_expansion_card=chatmauve` plugged it at
        // slot 3, and the single-instance pass then dropped slot 7's
        // (bug hunt 2026-12-17).
        if (slot == 7 && effectivePlan_[slot] == "chatmauve" && !builtinRgb) {
            log().info("Slots",
                "Slot " + std::to_string(slot) +
                " = Le Chat Mauve RGB (rear video-connector adapter) on " +
                std::string(cfg.displayName));
            continue;
        }

        // The Mockingboard 4c is the other card a slotless machine can
        // carry: it sits in the //c's CPU socket and answers at $C400-$C4FF
        // once written to (`SlotPeripheral::iicRomWindowPage`,
        // `Memory::iicExpansionAwake_`); the machine's own IOU mouse keeps
        // slot 4. POM2 holds it on virtual slot 3 only, read from
        // `iic_expansion_card` — a //e's Mockingboard in slot 3 or 7 used to
        // come along into every //c. DIGIDREAM, a "SPECIAL IIc/MB4C" release
        // in the corpus, prints "KO" and spins without one.
        if (slot == 3 && effectivePlan_[slot] == "mockingboard") {
            log().debug("Slots",
                "Slot " + std::to_string(slot) +
                " = Mockingboard 4c (internal expansion connector, $C400) on " +
                std::string(cfg.displayName));
            continue;
        }

        log().info("Slots",
            "Slot " + std::to_string(slot) + " left empty on " +
            std::string(cfg.displayName) +
            " (no physical slot connector on this model); user setting '" +
            effectivePlan_[slot] + "' ignored");
        effectivePlan_[slot].clear();
    }

    // Profile fixtures are trusted and can legitimately repeat (the //c has
    // two built-in serial ports). User-selected cards are single-instance
    // unless their storage and settings models are explicitly per-slot.
    for (int slot = 1; slot <= 7; ++slot) {
        const std::string card = effectivePlan_[slot];
        if (card.empty() || isMultiInstance(card) ||
            cfg.builtInSlots[slot].has_value()) {
            continue;
        }

        int first = -1;
        for (int candidate = 1; candidate <= 7; ++candidate) {
            if (effectivePlan_[candidate] == card) {
                first = candidate;
                break;
            }
        }
        if (first == slot) continue;

        log().warn("Slots",
            "Slot " + std::to_string(slot) + " requested '" + card +
            "' but that card is already in slot " + std::to_string(first) +
            " — leaving slot " + std::to_string(slot) + " empty");
        // Remember WHAT was dropped. The plan now says "empty" while the
        // user's saved `slot_N_card` still names the card, and the shutdown
        // writer persists the plan — so without this it wrote "" over a key
        // the user never touched, losing the card for good on the next
        // launch. (hunt #4 #7: the Abstraction Levels swap is the reliable
        // way to trip it.)
        dedupCleared_[slot] = card;
        effectivePlan_[slot].clear();
    }

    resetDraft();
    return effectivePlan_;
}

bool SlotConfigurationCoordinator::wouldDuplicate(const std::string& cardKey,
                                                  int exceptSlot) const noexcept
{
    if (cardKey.empty() || isMultiInstance(cardKey)) return false;
    for (int slot = 1; slot <= 7; ++slot) {
        if (slot == exceptSlot) continue;
        if (effectivePlan_[static_cast<std::size_t>(slot)] == cardKey)
            return true;
    }
    return false;
}

SlotConfigurationCoordinator::LiveSnapshot
SlotConfigurationCoordinator::captureLive(const SlotBus& bus) const
{
    LiveSnapshot snapshot;
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        const auto* peripheral = bus.peripheral(slot);
        if (!peripheral) continue;
        snapshot.keys[slot] = liveCardKey(*peripheral);
        snapshot.names[slot] = std::string(peripheral->name());
    }
    return snapshot;
}

} // namespace pom2
