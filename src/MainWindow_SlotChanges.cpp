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

// Validate and persist user edits. Building the resulting machine is
// handled by MainWindow_SlotConfig.cpp and the slot rebuild coordinator.

#include "MainWindow.h"
#include "DevicePanelCoordinator.h"
#include "Logger.h"
#include "Settings.h"
#include "SlotCardCatalog.h"
#include "SlotCardFactory.h"
#include "SlotConfigurationCoordinator.h"
#include "SlotCardPolicy.h"
#include "SlotRestart.h"
#include "SystemProfile.h"
#include "Utf8Path.h"

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>

bool MainWindow::setChatMauveInvertBit7(bool v)
{
    // Resolves the card under the lock, writes, unlocks, then persists.
    return devicePanelCoordinator_->setChatMauveInvertBit7(v);
}

bool MainWindow::setSlotCardFromCli(int slot, const std::string& key,
                                    std::string& error)
{
    const auto& cfg = pom2::profileConfig(activeProfile);
    if (cfg.noPhysicalSlots) {
        error = "this machine has no expansion slots";
        return false;
    }
    if (slot < 1 || slot > 7) { error = "slot must be 1-7"; return false; }
    bool known = false;
    for (const auto& ct : pom2::kCardTypes) known = known || key == ct.key;
    if (!known) { error = "unknown card key \"" + key + "\""; return false; }
    if (const char* reason = pom2::slots::profileConflict(cfg, key)) {
        error = reason;
        return false;
    }
    // A single-instance card already in another slot: resolve() would keep
    // the LOWEST slot and empty this one, while the call reported success and
    // left a key in state.cfg doing nothing (`--slot 5=grappler` with the
    // default Grappler+ in slot 1). Refuse it up front instead.
    if (slotConfigCoordinator_->wouldDuplicate(key, slot)) {
        error = "'" + key + "' is already plugged into another slot and only "
                "one may be fitted";
        return false;
    }
    const std::string settingKey = pom2::slotCardSettingKey(cfg, slot);
    const bool hadKey = settings->has(settingKey);
    const std::string previous = settings->getString(settingKey, "");
    settings->setString(settingKey, key);
    // Saved only once the machine took it: saving first left a refused card
    // in state.cfg, to come back at the next launch.
    if (!restartEmulationFromSettings()) {
        if (hadKey) settings->setString(settingKey, previous);
        else        settings->erase(settingKey);
        error = "the slot rebuild was refused";
        return false;
    }
    if (!settingsReadOnly()) (void)settings->save();
    return true;
}

bool MainWindow::applySlotChanges(std::array<std::string, 8> draft,
                                  std::string chatMauveVariant,
                                  int ramWorksBanks,
                                  std::array<std::optional<std::string>, 2> videotermRoms)
{
    // Slot Configuration and Display ▸ Graphics card share this transaction.
    // Take the draft and staged options by value because a successful rebuild
    // clears the panel's edits. A refused rebuild restores the original keys,
    // including their absence.
    const auto& profileCfg = pom2::profileConfig(activeProfile);
    const std::string cmVariantLive =
        settings->getString("chatmauve_variant", "feline");
    if (draft[3] != "videoterm") videotermRoms = {};
    for (auto& path : videotermRoms) {
        if (!path || path->empty()) continue;
        std::error_code error;
        const auto absolute = std::filesystem::absolute(pom2::fsPath(*path), error);
        if (error || pom2::SlotCardFactory::readVideotermCharacterRom(pom2::utf8(absolute)).empty()) {
            tapeStatusMessage = "The selected Videoterm ROM must be a readable 2 KiB file. " + *path;
            tapeStatusUntil = lastFrameTime + 8.0;
            pom2::log().warn("Videoterm", tapeStatusMessage);
            return false;
        }
        *path = pom2::utf8(absolute);
    }

    // Persist ONLY user-editable slots. The panel force-feeds the
    // draft with the profile's built-in cards and force-empties the
    // non-existent connectors on a noPhysicalSlots machine (see the
    // rows above), so persisting all seven here clobbered the
    // user's saved //e-era slot_N_card keys whenever Apply was
    // clicked on a //c-class profile. Same guard as the
    // ~MainWindow shutdown persist path; the capture/undo rule
    // (absent stays absent) lives in writeDraftKeys.
    //
    // In a LOADED SESSION the machine runs the session's layout, not the
    // one the keys describe: only the slots the user changed here are
    // written, and the rebuild reads the staged plan instead of the keys
    // (setPlanOverride below). Writing the whole draft replaced six slots
    // the user never touched (bug hunt 2026-11-29).
    const bool inSession = sessionMachineActive_;
    const auto sessionBaseline = slotCards;
    const auto slotWrites = slotConfigCoordinator_->writeDraftKeys(
        *settings, profileCfg, draft, inSession ? &sessionBaseline : nullptr);
    // Captured, not read back as an int: a refused Apply on a fresh
    // install wrote `ramworks_banks=1` where there had been no key —
    // SettingRebuild.h's "absent stays absent" (bug hunt 2026-11-17).
    pom2::Settings::Saved prevRamWorks;
    bool ramWorksChanged = false;
    if (ramWorksBanks >= 0 &&
        ramWorksBanks != settings->getInt("ramworks_banks", 1)) {
        prevRamWorks = settings->capture("ramworks_banks");
        settings->setInt("ramworks_banks", ramWorksBanks);
        ramWorksChanged = true;
    }
    pom2::Settings::Saved prevCmVariant;
    bool cmVariantChanged = false;
    if (!profileCfg.noPhysicalSlots &&
        !chatMauveVariant.empty() &&
        chatMauveVariant != cmVariantLive) {
        prevCmVariant = settings->capture("chatmauve_variant");
        settings->setString("chatmauve_variant", chatMauveVariant);
        cmVariantChanged = true;
    }
    std::array<pom2::Settings::Saved, 2> prevVideotermRoms;
    for (std::size_t socket = 0; socket < videotermRoms.size(); ++socket) {
        if (!videotermRoms[socket]) continue;
        const auto key = pom2::kVideotermCharacterRomKeys[socket];
        prevVideotermRoms[socket] = settings->capture(key);
        settings->setString(key, *videotermRoms[socket]);
    }
    auto undo = [&] {
        slotWrites.undo(*settings, profileCfg);
        if (cmVariantChanged)
            settings->restore("chatmauve_variant", prevCmVariant);
        if (ramWorksChanged)
            settings->restore("ramworks_banks", prevRamWorks);
        for (std::size_t socket = 0; socket < videotermRoms.size(); ++socket)
            if (videotermRoms[socket])
                settings->restore(pom2::kVideotermCharacterRomKeys[socket],
                                  prevVideotermRoms[socket]);
    };
    if (!settings->save()) {
        undo();
        tapeStatusMessage = "Slot changes not applied — settings could not be saved.";
        tapeStatusUntil = lastFrameTime + 8.0;
        pom2::log().warn("Slots", tapeStatusMessage);
        return false;
    }
    bool rebuilt;
    {
        const pom2::SessionSlotPlan plan(*slotConfigCoordinator_, inSession ? &draft : nullptr);
        rebuilt = restartEmulationFromSettings();
    }
    if (!rebuilt) {
        // The live machine was deliberately left intact. Restore the
        // persisted mapping too, otherwise the refused draft would be
        // applied silently on the next launch.
        undo();
        if (!settings->save())
            pom2::log().error("Slots",
                "Could not persist the previous slot mapping after a refused rebuild.");
        return false;
    }
    // restartEmulationFromSettings also captured live media paths
    // after the first save; make those refreshed values durable.
    if (!settings->save()) {
        tapeStatusMessage =
            "Slots applied, but updated settings could not be saved.";
        tapeStatusUntil = lastFrameTime + 8.0;
        pom2::log().warn("Slots", tapeStatusMessage);
    }
    slotConfigCoordinator_->resetDraft();
    chatMauveVariantDraft_.clear();   // staged change consumed
    ramWorksDraft_ = -1;
    videotermRomDraft_ = {};
    return true;
}

bool MainWindow::refuseRebuildOverStagedSlots()
{
    if (stagedSlotChangeCount() == 0) return false;
    tapeStatusMessage = "Apply or discard Slot Configuration's staged changes first.";
    tapeStatusUntil   = lastFrameTime + 6.0;
    pom2::log().warn("Abstraction", tapeStatusMessage);
    return true;
}

bool MainWindow::swapSlotCardVariant(const char* fromKey, const char* toKey)
{
    // In place, in the slot the card already occupies: the two keys are the
    // same peripheral at two abstraction levels, so moving it would be a
    // second, unasked-for change (and would break any software that has the
    // slot number baked in, which for a mouse or a printer is most of it).
    int slot = -1;
    for (int s = 1; s <= 7; ++s)
        if (slotCards[s] == fromKey) { slot = s; break; }
    if (slot < 0) return false;
    // Applied through Slot Configuration's Apply below, whose rebuild
    // reseeds the draft: staged edits there would be lost without a word.
    if (refuseRebuildOverStagedSlots()) return false;

    // savedSlotCardKey for the guard (a //c's adapter may still be carried in
    // the pre-split `slot_7_card`). The undo is applySlotChanges' below.
    const std::string previous =
        pom2::savedSlotCardKey(*settings, pom2::profileConfig(activeProfile), slot);

    // `slotCards[]` is the RESOLVED plan, so on a profile-forced slot it holds
    // the PROFILE's card, not the user's saved choice — writing the swap back
    // there clobbers an unrelated //e-era card key (the //c on-board Mouse in
    // slot 4 over a saved `mockingboard`), and the swap would not even take
    // live effect because the rebuild re-forces the built-in. Same guard as
    // the ~MainWindow persist loop and Slot Config's Apply.
    if (!pom2::slotKeyIsUserChoice(pom2::profileConfig(activeProfile), slot,
                                   toKey, previous)) {
        tapeStatusMessage = std::string("Slot ") + std::to_string(slot) +
                            " is a built-in of this profile — " + fromKey +
                            " cannot be swapped for " + toKey + " here.";
        tapeStatusUntil   = lastFrameTime + 6.0;
        pom2::log().warn("Abstraction", tapeStatusMessage);
        return false;
    }

    // The two keys are one peripheral at two abstraction levels, but `toKey`
    // is still a distinct catalog entry — and if another slot already holds
    // it, the single-instance rule in resolve() will empty ONE of the two
    // slots on the next rebuild, taking that slot's saved `slot_N_card` with
    // it when the session exits. Refuse instead: silently deleting a card the
    // user plugged elsewhere is not an abstraction-level change.
    // (hunt #4 #7: slot 2 = cffa + slot 5 = hdv, then "use H1" on the HDV row.)
    if (slotConfigCoordinator_->wouldDuplicate(toKey, slot)) {
        tapeStatusMessage = std::string(toKey) +
                            " is already plugged into another slot — remove it "
                            "there before switching slot " +
                            std::to_string(slot) + " to it.";
        tapeStatusUntil   = lastFrameTime + 6.0;
        pom2::log().warn("Abstraction", tapeStatusMessage);
        return false;
    }

    // Through Slot Configuration's Apply: in a loaded session it writes the
    // change against the session's layout (its baseline, its plan
    // override), where this path used to write the user's own slot key
    // from the session's plan and rebuild from the user's layout — the
    // session's cards gone, the user's key overwritten (bug hunt
    // 2026-12-09). The refusal handling (absent stays absent) is there too.
    std::array<std::string, 8> draft = slotCards;
    draft[static_cast<std::size_t>(slot)] = toKey;
    if (!applySlotChanges(std::move(draft), std::string(), -1)) {
        if (tapeStatusMessage.empty() || lastFrameTime >= tapeStatusUntil) {
            tapeStatusMessage = std::string("Could not rebuild the machine with ") +
                                toKey + " — kept " + fromKey + ".";
            tapeStatusUntil   = lastFrameTime + 6.0;
        }
        return false;
    }
    pom2::log().info("Abstraction",
                     "slot " + std::to_string(slot) + ": " + fromKey +
                     " -> " + toKey);
    return true;
}
