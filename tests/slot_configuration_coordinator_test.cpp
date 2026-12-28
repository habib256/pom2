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

// Slot-configuration policy smoke test.
//
// The frontend builds card objects, but the effective mapping is owned and
// resolved by SlotConfigurationCoordinator. Pin the rules which previously
// lived as mutable policy in MainWindow.cpp.

#include "CffaCard.h"
#include "Cffa3000Card.h"
#include "ClockCard.h"
#include "Settings.h"
#include "DiskIICard.h"
#include "scsi/AppleScsiCard.h"
#include "EchoPlusCard.h"
#include "EchoPlusTMS5220Card.h"
#include "FujiNetCard.h"
#include "FourPlayCard.h"
#include "SnesMaxCard.h"
#include "FujiNetCardFactory.h"
#include "AppleParallelCard.h"
#include "VidexVideotermCard.h"
#include "VidHDCard.h"
#include "GrapplerCard.h"
#include "GrapplerClassicCard.h"
#include "LeChatMauveCard.h"
#include "LironCard.h"
#include "Mockingboard.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "PhasorCard.h"
#include "PrinterCard.h"
#include "ProDOSHardDiskCard.h"
#include "SlotCardCatalog.h"
#include "SlotConfigurationCoordinator.h"
#include "SlotBus.h"
#include "SmartPortCard.h"
#include "SoftCardZ80.h"
#include "AlsCpmCard.h"
#include "SoftCardIICard.h"
#include "ApplicardCard.h"
#include "SaturnCard.h"
#include "Ccs7710Card.h"
#include "Dan2Card.h"
#include "EzColorCard.h"
#include "VidexUltratermCard.h"
#include "SuperSerialCard.h"
#include "TranswarpCard.h"
#include "SlinkyCard.h"
#include "SamCard.h"
#include "AlfMusicCard.h"
#include "MountainMusicSystem.h"
#include "PorteParoleCard.h"
#include "PassportMidiCard.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "WorkstationCard.h"

#include <array>
#include <cassert>
#include <cstdio>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using Coordinator = pom2::SlotConfigurationCoordinator;
static_assert(std::is_same_v<
    decltype(std::declval<Coordinator&>().effectivePlan()),
    const Coordinator::CardMap&>);

int main()
{
    pom2::Settings settings;
    pom2::SlotConfigurationCoordinator slots;

    // Fresh-install //e mapping.
    const auto& defaults = slots.resolve(settings,
        pom2::SystemProfile::AppleIIe);
    assert(defaults[0].empty());
    assert(defaults[1] == "grappler");
    assert(defaults[2] == "mockingboard");   // DIX scans $C7→$C1 for its 6522
    assert(defaults[3].empty());
    assert(defaults[4] == "mouseaw");        // Apple's mouse slot; Extasie hard-codes $C4xx
    assert(defaults[5] == "smartport35");
    assert(defaults[6] == "diskii");
    assert(defaults[7] == "chatmauve");

    // //c profiles start with the CPU-socket Mockingboard 4c fitted. A saved
    // empty setting is an explicit removal, not a missing key.
    {
        pom2::Settings iicSettings;
        pom2::SlotConfigurationCoordinator iicSlots;
        for (auto profile : {pom2::SystemProfile::AppleIIc,
                             pom2::SystemProfile::AppleIIcPAL,
                             pom2::SystemProfile::AppleIIcPlus}) {
            const auto& plan = iicSlots.resolve(iicSettings, profile);
            assert(plan[3] == "mockingboard");
            assert(plan[4] == "iicmouse");
        }
        // A //e's slot 3 does not take it.
        assert(iicSlots.resolve(iicSettings, pom2::SystemProfile::AppleIIe)[3].empty());
        iicSettings.setString("iic_expansion_card", "");
        assert(iicSlots.resolve(iicSettings, pom2::SystemProfile::AppleIIcPAL)[3].empty());

        // An empty value from before the default changed was written by a plain
        // quit: it goes, once. After that an empty value is the user's.
        pom2::adoptIicMockingboardDefault(iicSettings);
        assert(!iicSettings.has("iic_expansion_card"));
        assert(iicSlots.resolve(iicSettings, pom2::SystemProfile::AppleIIcPAL)[3] == "mockingboard");
        iicSettings.setString("iic_expansion_card", "");
        pom2::adoptIicMockingboardDefault(iicSettings);
        assert(iicSettings.has("iic_expansion_card"));
        assert(iicSlots.resolve(iicSettings, pom2::SystemProfile::AppleIIcPAL)[3].empty());

        // A card the user had fitted is left alone.
        pom2::Settings fitted;
        fitted.setString("iic_expansion_card", "mockingboard");
        pom2::adoptIicMockingboardDefault(fitted);
        assert(fitted.getString("iic_expansion_card", "") == "mockingboard");
    }

    // Staged edits have an explicit owner and cannot mutate the plan used to
    // build the current machine until settings are deliberately committed.
    slots.draft()[1] = "clock";
    assert(slots.draft()[1] == "clock");
    assert(slots.effectivePlan()[1] == "grappler");
    slots.resetDraft();
    assert(slots.draft() == slots.effectivePlan());

    // Ordinary cards are unique: the first requested occurrence wins.
    settings.setString("slot_1_card", "ssc");
    settings.setString("slot_2_card", "ssc");
    settings.setString("slot_3_card", "");
    settings.setString("slot_4_card", "");
    settings.setString("slot_5_card", "");
    settings.setString("slot_6_card", "");
    settings.setString("slot_7_card", "");
    const auto& unique = slots.resolve(settings,
        pom2::SystemProfile::AppleIIe);
    assert(unique[1] == "ssc");
    assert(unique[2].empty());

    // …but sound cards are NOT: TRIBU (the Unreeeal Superhero 3 tribute in
    // the corpus) is a two-card release — "use 4 AY-3-8910 (2 MOCKINGBOARD
    // SLOT#4/SLOT#5)" — and its player writes $C4xx and $C5xx in one pass.
    // The dedup used to empty slot 5 silently, and since the demo's own scan
    // still found slot 4 it ran, playing half its voices (bug hunt #19).
    settings.setString("slot_1_card", "");
    settings.setString("slot_2_card", "");
    settings.setString("slot_4_card", "mockingboard");
    settings.setString("slot_5_card", "mockingboard");
    const auto& pair = slots.resolve(settings, pom2::SystemProfile::AppleIIe);
    assert(pair[4] == "mockingboard" && pair[5] == "mockingboard" &&
           "two Mockingboards must both survive");
    assert(slots.dedupCleared(5).empty());
    settings.setString("slot_4_card", "");
    settings.setString("slot_5_card", "");

    // Storage devices with per-slot state deliberately support multiples.
    settings.setString("slot_1_card", "diskii");
    settings.setString("slot_2_card", "diskii");
    settings.setString("slot_3_card", "cffa");
    settings.setString("slot_4_card", "cffa");
    settings.setString("slot_5_card", "smartport35");
    settings.setString("slot_6_card", "smartport35");
    const auto& multiple = slots.resolve(settings,
        pom2::SystemProfile::AppleIIe);
    assert(multiple[1] == "diskii" && multiple[2] == "diskii");
    assert(multiple[3] == "cffa" && multiple[4] == "cffa");
    assert(multiple[5] == "smartport35" && multiple[6] == "smartport35");

    // A //c has fixed virtual devices and no physical expansion slots. Its
    // two built-in SSCs are a legitimate duplicate; a rear Chat Mauve video
    // adapter remains allowed because it does not use the expansion bus.
    settings.setString("slot_1_card", "phasor");
    settings.setString("slot_2_card", "uthernet");
    settings.setString("slot_3_card", "cffa");
    settings.setString("slot_4_card", "mockingboard");
    settings.setString("slot_5_card", "hdv");
    settings.setString("slot_6_card", "clock");
    settings.setString("slot_7_card", "chatmauve");
    settings.setString("system_profile",
        std::string(pom2::profileConfig(pom2::SystemProfile::AppleIIc).key));
    const auto& iic = slots.resolve(settings,
        pom2::SystemProfile::AppleIIc);
    assert(iic[1] == "ssc" && iic[2] == "ssc");
    assert(iic[3] == "mockingboard");   // the //c's own 4c, not the //e's slot-3 CFFA
    assert(iic[4] == "iicmouse");
    assert(iic[5] == "smartport35");
    assert(iic[6] == "diskii");
    assert(iic[7] == "chatmauve");

    assert(pom2::SlotConfigurationCoordinator::isMultiInstance("diskii"));
    assert(pom2::SlotConfigurationCoordinator::isMultiInstance("mockingboard"));
    assert(pom2::SlotConfigurationCoordinator::isMultiInstance("phasor"));
    // The MEGA Audio emulates two Mockingboards, each in its own slot.
    assert(pom2::SlotConfigurationCoordinator::isMultiInstance("megaaudio"));
    assert(!pom2::SlotConfigurationCoordinator::isMultiInstance("ssc"));

    // Live topology is copied from SlotBus, independently of the effective
    // configuration. Exact implementation variants keep distinct keys.
    SlotBus bus;
    std::vector<std::string> seenLiveKeys;
    auto expectLiveKey = [&](std::unique_ptr<SlotPeripheral> card,
                             const char* expected) {
        bus.plug(3, std::move(card));
        const auto live = slots.captureLive(bus);
        assert(live.keys[3] == expected);
        assert(live.plugged(3));
        assert(!live.names[3].empty());
        seenLiveKeys.emplace_back(expected);
    };
    expectLiveKey(std::make_unique<DiskIICard>(3), "diskii");
    expectLiveKey(std::make_unique<ProDOSHardDiskCard>(3), "hdv");
    expectLiveKey(std::make_unique<pom2::CffaCard>(3), "cffa");
    expectLiveKey(std::make_unique<pom2::Cffa3000Card>(3), "cffa3");
    expectLiveKey(std::make_unique<pom2::SmartPortCard>(3), "smartport35");
    auto superDrive = std::make_unique<pom2::SmartPortCard>(3);
    superDrive->setSuperDriveMode(true);
    expectLiveKey(std::move(superDrive), "superdrive");
    expectLiveKey(std::make_unique<SuperSerialCard>(3), "ssc");
    expectLiveKey(std::make_unique<PrinterCard>(3), "printer");
    expectLiveKey(std::make_unique<GrapplerCard>(3), "grappler");
    expectLiveKey(std::make_unique<GrapplerClassicCard>(3), "grappler1");
    expectLiveKey(std::make_unique<AppleParallelCard>(3), "pic");
    expectLiveKey(std::make_unique<VidexVideotermCard>(3), "videoterm");
    expectLiveKey(std::make_unique<VidHDCard>(3), "vidhd");
    expectLiveKey(std::make_unique<ClockCard>(3), "clock");
    expectLiveKey(std::make_unique<SoftCardZ80>(), "softcard");
    expectLiveKey(std::make_unique<AlsCpmCard>(), "alscpm");
    expectLiveKey(std::make_unique<SoftCardIICard>(), "softcard2");
    expectLiveKey(std::make_unique<ApplicardCard>(), "applicard");
    expectLiveKey(std::make_unique<SaturnCard>(), "saturn");
    expectLiveKey(std::make_unique<Ccs7710Card>(1), "ccs7710");
    expectLiveKey(std::make_unique<Dan2Card>(7), "dan2");
    expectLiveKey(std::make_unique<EzColorCard>(), "ezcolor");
    expectLiveKey(std::make_unique<VidexUltratermCard>(3), "ultraterm");
    expectLiveKey(std::make_unique<LeChatMauveCard>(3), "chatmauve");
    expectLiveKey(std::make_unique<MouseCard>(3), "mouse");
    expectLiveKey(std::make_unique<MouseCardAppleWin>(3), "mouseaw");
    expectLiveKey(std::make_unique<MockingboardCard>(
        3, MockingboardCard::Variant::AC), "mockingboard");
    expectLiveKey(std::make_unique<MockingboardCard>(
        3, MockingboardCard::Variant::SoundI), "mockingboard_i");
    expectLiveKey(std::make_unique<MockingboardCard>(
        3, MockingboardCard::Variant::SoundII), "mockingboard_c");
    expectLiveKey(std::make_unique<MockingboardCard>(
        3, MockingboardCard::Variant::MegaAudio), "megaaudio");
    expectLiveKey(std::make_unique<PhasorCard>(3), "phasor");
    expectLiveKey(std::make_unique<EchoPlusCard>(3), "echoplus");
    expectLiveKey(std::make_unique<EchoPlusTMS5220Card>(3), "echoplus_tms");
    expectLiveKey(std::make_unique<pom2::UthernetCard>(3), "uthernet");
    expectLiveKey(std::make_unique<pom2::UthernetIICard>(3), "uthernet2");
    expectLiveKey(pom2::makeFujiNetCard(3), "fujinet");
    // hunt #4 #31g: these three had no liveCardKey branch, so captureLive()
    // reported their slot as empty and every "planned vs plugged" comparison
    // showed a pending change that could not be applied away.
    expectLiveKey(std::make_unique<pom2::WorkstationCard>(3), "workstation");
    expectLiveKey(std::make_unique<pom2::FourPlayCard>(3), "4play");
    expectLiveKey(std::make_unique<pom2::SnesMaxCard>(3), "snesmax");
    expectLiveKey(std::make_unique<pom2::TranswarpCard>(3), "transwarp");
    expectLiveKey(std::make_unique<pom2::SlinkyCard>(3), "slinky");
    expectLiveKey(std::make_unique<pom2::SamCard>(3), "sam");
    expectLiveKey(std::make_unique<pom2::SamCard>(3, pom2::SamCard::Variant::MegaAudio),
                  "megaaudio_sam");
    expectLiveKey(std::make_unique<pom2::AlfMusicCard>(3), "alf");
    expectLiveKey(std::make_unique<pom2::MusicSystemCard1>(), "mcms1");
    expectLiveKey(std::make_unique<pom2::MusicSystemCard2>(), "mcms2");
    expectLiveKey(std::make_unique<pom2::PorteParoleCard>(4), "porteparole");
    expectLiveKey(std::make_unique<pom2::PassportMidiCard>(2), "passportmidi");
    expectLiveKey(std::make_unique<pom2::scsi::AppleScsiCard>(
                      std::array<uint8_t, 16384>{}), "scsi-revc");
    expectLiveKey(std::make_unique<pom2::LironCard>(3), "liron");

    // Every catalog key a live card can carry must round-trip. Keys with no
    // distinct card object of their own are listed explicitly so ADDING a
    // card type without teaching liveCardKey about it fails here.
    {
        static const char* kNoLiveObject[] = {
            "",       // the empty slot
        };
        for (const auto& ct : pom2::kCardTypes) {
            bool exempt = false;
            for (const char* e : kNoLiveObject)
                if (std::string(ct.key) == e) exempt = true;
            if (exempt) continue;
            bool seen = false;
            for (const std::string& k : seenLiveKeys)
                if (k == ct.key) seen = true;
            if (!seen)
                std::fprintf(stderr,
                    "catalog key '%s' has no liveCardKey branch\n", ct.key);
            assert(seen && "SlotConfigurationCoordinator::liveCardKey is "
                           "missing a catalog card type");
        }
    }

    // ── hunt #4 #7: the de-dup must not eat the user's saved key ────────
    // Two slots asking for the same single-instance card: resolve() empties
    // the SECOND one. The shutdown writer persists the plan, so without a
    // record of WHAT was dropped it wrote "" over slot_5_card and the card
    // was gone on the next launch.
    settings.setString("slot_1_card", "");
    settings.setString("slot_2_card", "hdv");
    settings.setString("slot_3_card", "");
    settings.setString("slot_4_card", "");
    settings.setString("slot_5_card", "hdv");
    settings.setString("slot_6_card", "diskii");
    settings.setString("slot_7_card", "");
    const auto& dedup = slots.resolve(settings, pom2::SystemProfile::AppleIIe);
    assert(dedup[2] == "hdv");
    assert(dedup[5].empty());
    assert(slots.dedupCleared(5) == "hdv");
    assert(slots.dedupCleared(2).empty());
    assert(slots.dedupCleared(6).empty());          // multi-instance, kept
    // ...and the Abstraction Levels swap must refuse before it gets there.
    assert(slots.wouldDuplicate("hdv", 5));         // slot 2 already has it
    assert(!slots.wouldDuplicate("hdv", 2));        // that IS the holder
    assert(!slots.wouldDuplicate("diskii", 3));     // multi-instance
    assert(!slots.wouldDuplicate("", 3));
    assert(!slots.wouldDuplicate("cffa", 3));       // nobody holds it

    // ── bug hunt 2026-10-06: a Videx saved on a ][+ must not follow the
    // user onto a //e. The picker refused it there, resolve() did not: the
    // card's $C0Bx decode then cut Le Chat Mauve's Eve window. Dropped on
    // every iieMode profile, kept on the ][ / ][+, and remembered so the
    // ][+ key survives the //e session's shutdown write.
    settings.setString("slot_1_card", "");
    settings.setString("slot_2_card", "");
    settings.setString("slot_3_card", "videoterm");
    settings.setString("slot_4_card", "");
    settings.setString("slot_5_card", "");
    settings.setString("slot_6_card", "diskii");
    settings.setString("slot_7_card", "");
    for (auto profile : { pom2::SystemProfile::AppleIIeUnenhanced,
                          pom2::SystemProfile::AppleIIe,
                          pom2::SystemProfile::AppleIIePAL }) {
        const auto& plan = slots.resolve(settings, profile);
        assert(plan[3].empty());
        assert(slots.dedupCleared(3) == "videoterm");
    }
    const auto& iiplus = slots.resolve(settings, pom2::SystemProfile::AppleIIPlus);
    assert(iiplus[3] == "videoterm");
    assert(slots.dedupCleared(3).empty());

    // The VidHD is the mirror case: a //e card (its SHR lives in aux RAM),
    // kept on every slotted //e, dropped on the ][ / ][+ and remembered.
    settings.setString("slot_3_card", "vidhd");
    for (auto profile : { pom2::SystemProfile::AppleIIeUnenhanced,
                          pom2::SystemProfile::AppleIIe,
                          pom2::SystemProfile::AppleIIePAL }) {
        const auto& plan = slots.resolve(settings, profile);
        assert(plan[3] == "vidhd");
        assert(slots.dedupCleared(3).empty());
    }
    for (auto profile : { pom2::SystemProfile::AppleII,
                          pom2::SystemProfile::AppleIIPlus }) {
        const auto& plan = slots.resolve(settings, profile);
        assert(plan[3].empty());
        assert(slots.dedupCleared(3) == "vidhd");
    }

    // The SuperDrive card: the factory builds it on a //e only, enhanced or
    // not ([B] Apple's owner's guide says "Apple IIe"; [C] the card's host
    // code is NMOS-only on the //e branch — SystemProfile.h). On a ][ / ][+
    // the saved key used to reach the factory, be refused in silence, and
    // leave a staged change that never cleared (bug hunt 2026-11-01 round
    // 4). Dropped and remembered instead.
    settings.setString("slot_3_card", "");
    settings.setString("slot_5_card", "superdrive");
    for (auto profile : { pom2::SystemProfile::AppleIIe,
                          pom2::SystemProfile::AppleIIePAL,
                          pom2::SystemProfile::AppleIIeUnenhanced,
                          pom2::SystemProfile::AppleIIeUnenhancedPAL }) {
        assert(pom2::superDriveFitsProfile(profile));
        const auto& plan = slots.resolve(settings, profile);
        assert(plan[5] == "superdrive");
        assert(slots.dedupCleared(5).empty());
    }
    for (auto profile : { pom2::SystemProfile::AppleII,
                          pom2::SystemProfile::AppleIIPlus }) {
        assert(!pom2::superDriveFitsProfile(profile));
        const auto& plan = slots.resolve(settings, profile);
        assert(plan[5].empty() && "a SuperDrive the factory refuses stayed in the plan");
        assert(slots.dedupCleared(5) == "superdrive");
    }
    settings.setString("slot_5_card", "");

    // A live failure/absence must never erase the effective request. This is
    // the contract that preserves a CFFA assignment while its ROM is missing.
    settings.setString("slot_1_card", "cffa");
    settings.setString("slot_2_card", "");
    settings.setString("slot_3_card", "");
    settings.setString("slot_4_card", "");
    settings.setString("slot_5_card", "");
    settings.setString("slot_6_card", "");
    settings.setString("slot_7_card", "");
    slots.resolve(settings, pom2::SystemProfile::AppleIIe);
    assert(slots.effectivePlan()[1] == "cffa");
    (void)slots.captureLive(SlotBus{});
    assert(slots.effectivePlan()[1] == "cffa");

    // ── The //c DB-15 adapter can be REMOVED, and the removal sticks ─────
    // resolve() plugs the adapter from the pre-split `slot_7_card` whenever
    // the //c's own `iic_rgb_adapter` key is absent. The persist guards were
    // handed the RAW key instead, so Apply saw "the user never saved an
    // adapter", `slotKeyIsUserChoice` refused to write the removal, and the
    // carry-over put the adapter straight back — on the next rebuild and on
    // every later launch. The DB-15 row was a dead control.
    {
        pom2::Settings cfgSettings;
        const auto& iicCfg = pom2::profileConfig(pom2::SystemProfile::AppleIIc);
        const auto& iieCfg = pom2::profileConfig(pom2::SystemProfile::AppleIIe);
        const std::string adapterKey = pom2::slotCardSettingKey(iicCfg, 7);
        assert(adapterKey == "iic_rgb_adapter");

        // A pre-split state.cfg of a //c: the adapter lives in the shared key.
        cfgSettings.setString("system_profile", std::string(iicCfg.key));
        cfgSettings.setString("slot_7_card", "chatmauve");
        assert(!cfgSettings.has(adapterKey));
        // What resolve() plugs and what the persist guards are told agree.
        assert(pom2::savedSlotCardKey(cfgSettings, iicCfg, 7) == "chatmauve");
        pom2::SlotConfigurationCoordinator iicSlots;
        assert(iicSlots.resolve(cfgSettings, pom2::SystemProfile::AppleIIc)[7] ==
               "chatmauve");
        // ...so emptying the row IS a user choice and gets persisted.
        assert(pom2::slotKeyShouldPersist(iicCfg, 7, "",
                   pom2::savedSlotCardKey(cfgSettings, iicCfg, 7), ""));

        // Apply writes it, and the carry-over retires: the adapter stays off.
        cfgSettings.setString(adapterKey, "");
        assert(pom2::savedSlotCardKey(cfgSettings, iicCfg, 7).empty());
        assert(iicSlots.resolve(cfgSettings, pom2::SystemProfile::AppleIIc)[7].empty());

        // The //e's own slot 7 is untouched by all of it — that is what the
        // key split is for.
        assert(pom2::savedSlotCardKey(cfgSettings, iieCfg, 7) == "chatmauve");
        assert(iicSlots.resolve(cfgSettings, pom2::SystemProfile::AppleIIe)[7] ==
               "chatmauve");

        // A //e's slot 7 is not a //c choice, even the Chat Mauve (the //e's
        // fresh-install default): a //e configuration carries nothing over
        // (bug hunt 2026-12-09).
        pom2::Settings iieQuit;
        iieQuit.setString("system_profile", std::string(iieCfg.key));
        iieQuit.setString("slot_7_card", "chatmauve");
        assert(pom2::savedSlotCardKey(iieQuit, iicCfg, 7).empty());
        pom2::SlotConfigurationCoordinator fresh;
        assert(fresh.resolve(iieQuit, pom2::SystemProfile::AppleIIc)[7].empty());

        // The carry-over only ever reads as the ADAPTER: a //e card left in
        // slot 7 is not a //c DB-15 choice.
        pom2::Settings otherCard;
        otherCard.setString("slot_7_card", "mockingboard");
        assert(pom2::savedSlotCardKey(otherCard, iicCfg, 7).empty());
        assert(!pom2::slotKeyShouldPersist(iicCfg, 7, "",
                   pom2::savedSlotCardKey(otherCard, iicCfg, 7), ""));

        // An explicitly SAVED adapter needs no carry-over, and an absent
        // shared key answers empty rather than the default map.
        pom2::Settings ownKey;
        ownKey.setString(adapterKey, "chatmauve");
        assert(pom2::savedSlotCardKey(ownKey, iicCfg, 7) == "chatmauve");
        pom2::Settings nothing;
        assert(pom2::savedSlotCardKey(nothing, iicCfg, 7).empty());
        assert(pom2::savedSlotCardKey(nothing, iieCfg, 6).empty());
    }

    // ── A loaded session's Apply writes only the slots the user changed ──
    // (bug hunt 2026-11-29). A session brings its own layout; the user's
    // keys describe the user's machine. Applying one SoftCard in a session
    // used to write the session's WHOLE plan into slot_N_card — six slots
    // the user never touched — because the rebuild reads its plan from
    // settings. Now: writeDraftKeys(.., &baseline) writes the changed slot
    // only, and the rebuild reads the staged plan through setPlanOverride.
    {
        const auto& cfg = pom2::profileConfig(pom2::SystemProfile::AppleIIe);
        pom2::Settings user;
        // The user's machine: two explicit keys, the rest ABSENT (= the
        // default map). Absent must stay absent.
        user.setString("slot_2_card", "phasor");
        user.setString("slot_6_card", "diskii");
        auto snapshotKeys = [&] {
            std::array<pom2::Settings::Saved, 8> keys{};
            for (int s = 1; s <= 7; ++s)
                keys[static_cast<std::size_t>(s)] =
                    user.capture(pom2::slotCardSettingKey(cfg, s));
            return keys;
        };
        auto sameKeys = [](const std::array<pom2::Settings::Saved, 8>& a,
                           const std::array<pom2::Settings::Saved, 8>& b, int except) {
            for (int s = 1; s <= 7; ++s) {
                if (s == except) continue;
                const auto i = static_cast<std::size_t>(s);
                if (a[i].present != b[i].present || a[i].value != b[i].value) return false;
            }
            return true;
        };
        const auto before = snapshotKeys();

        pom2::SlotConfigurationCoordinator c;
        (void)c.resolve(user, pom2::SystemProfile::AppleIIe);
        // The session's layout — nothing like the user's.
        const Coordinator::CardMap session = {
            "", "ssc", "mockingboard", "", "clock", "cffa", "diskii", "" };
        // The user plugs a SoftCard into slot 4 in the session.
        Coordinator::CardMap draft = session;
        draft[4] = "softcard";

        // Before the fix Apply wrote every user-editable slot: what the
        // non-session path still does, and exactly what a session must not.
        {
            pom2::Settings old = user;
            const auto w = c.writeDraftKeys(old, cfg, draft, nullptr);
            int written = 0;
            for (bool b : w.written) written += b ? 1 : 0;
            assert(written == 7 && "outside a session every editable slot is written");
            assert(old.getString("slot_1_card", "?") == "ssc");
            assert(old.has("slot_7_card") && old.getString("slot_7_card", "?").empty());
            w.undo(old, cfg);
            for (int s = 1; s <= 7; ++s) {
                const auto k = pom2::slotCardSettingKey(cfg, s);
                const auto i = static_cast<std::size_t>(s);
                assert(old.has(k) == before[i].present);
                assert(old.getString(k, "") == before[i].value);
            }
        }

        // The session path: ONE key written, the six others untouched.
        const auto writes = c.writeDraftKeys(user, cfg, draft, &session);
        int written = 0;
        for (bool b : writes.written) written += b ? 1 : 0;
        assert(written == 1 && writes.written[4]);
        assert(user.getString("slot_4_card", "") == "softcard");
        assert(sameKeys(before, snapshotKeys(), 4) &&
               "untouched slots keep the user's keys, absent stays absent");
        assert(!user.has("slot_1_card") && !user.has("slot_7_card"));

        // The rebuild reads the staged plan, not the keys: the session's
        // layout plus the SoftCard. Without the override it would build the
        // user's machine (Phasor in 2, Grappler+ in 1) plus the SoftCard.
        c.setPlanOverride(draft);
        const auto& rebuilt = c.resolve(user, pom2::SystemProfile::AppleIIe);
        for (int s = 1; s <= 7; ++s)
            assert(rebuilt[static_cast<std::size_t>(s)] ==
                   draft[static_cast<std::size_t>(s)]);
        c.clearPlanOverride();
        assert(!c.hasPlanOverride());
        const auto& userPlan = c.resolve(user, pom2::SystemProfile::AppleIIe);
        assert(userPlan[2] == "phasor" && userPlan[1] == "grappler" &&
               userPlan[4] == "softcard");

        // The override still goes through the machine's rules: a built-in
        // //c slot is forced whatever the staged plan says.
        Coordinator::CardMap iicDraft = session;
        iicDraft[6] = "cffa";
        c.setPlanOverride(iicDraft);
        assert(c.resolve(user, pom2::SystemProfile::AppleIIc)[6] == "diskii");
        c.clearPlanOverride();

        // A refused rebuild puts back EXACTLY what was there.
        writes.undo(user, cfg);
        assert(sameKeys(before, snapshotKeys(), 0));
        assert(!user.has("slot_4_card"));

        // An unchanged draft in a session writes nothing at all.
        const auto none = c.writeDraftKeys(user, cfg, session, &session);
        assert(!none.any());
        assert(sameKeys(before, snapshotKeys(), 0));
        std::printf("  ok: a session's Apply writes only the slot the user changed\n");
    }

    std::printf("slot_configuration_coordinator_test: OK\n");
    return 0;
}
