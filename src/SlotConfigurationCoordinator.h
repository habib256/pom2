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

// Owns the two configuration values which are not machine topology:
//
//   effectivePlan_  settings after profile/uniqueness policy
//   draft_          staged UI edits, never applied implicitly
//
// SlotBus remains the sole authority for what is actually plugged. A live
// snapshot is copied from it explicitly instead of mutating either map when a
// ROM is missing or a session-only card is auto-provisioned.

#ifndef POM2_SLOT_CONFIGURATION_COORDINATOR_H
#define POM2_SLOT_CONFIGURATION_COORDINATOR_H

#include "SystemProfile.h"
#include "StorageCoordinator.h"

#include <array>
#include <cstddef>
#include <functional>
#include <string>

class SlotBus;

namespace pom2 {

class Settings;
class StateAccess;

/// The value a slot's card key was last SAVED as — the string every persist
/// guard (`slotKeyShouldPersist`, `slotKeyIsUserChoice`) must be given as its
/// `savedKey`. It is `settings.getString(slotCardSettingKey(cfg, slot))`
/// everywhere but one place: on a //c-class machine, slot 7 whose own
/// `iic_rgb_adapter` key is ABSENT inherits the pre-split `slot_7_card` when
/// that names the adapter AND the saved `system_profile` is a //c-class one
/// (a //e's slot 7 is not a //c choice) — because that is exactly the carry-over
/// `resolve()` plugs the adapter from.
///
/// Reading the raw key there made the two sides disagree. `resolve()` plugged
/// the DB-15 adapter from `slot_7_card` on every resolve, while Apply saw an
/// absent `iic_rgb_adapter` ("the user never saved an adapter") and
/// `slotKeyIsUserChoice` refused to persist its removal — so the carry-over
/// put the adapter straight back on the next rebuild and on every later
/// launch. The "Video expansion (DB-15)" row could not be emptied, ever.
/// With the carried value as `savedKey` the removal persists as
/// `iic_rgb_adapter=""`, `has()` becomes true, and the carry-over retires.
std::string savedSlotCardKey(const Settings& settings,
                             const ProfileConfig& cfg, int slot);

/// Once per configuration: an empty `iic_expansion_card` saved before
/// 2026-12-18 becomes absent, so the //c gets its default Mockingboard 4c.
/// The connector's default was empty then and every quit on a //c wrote it, so
/// that "" was no choice. Afterwards (`iic_4c_default_seen`) an empty value is
/// a removal and stays. Not for the browser, whose default was the 4c already.
void adoptIicMockingboardDefault(Settings& settings);

class SlotConfigurationCoordinator
{
public:
    using CardMap = std::array<std::string, 8>;

    struct LiveSnapshot {
        CardMap keys{};
        CardMap names{};

        bool plugged(int slot) const noexcept
        {
            return slot > 0 && slot < static_cast<int>(keys.size()) &&
                   !names[static_cast<std::size_t>(slot)].empty();
        }
    };

    /// Rebuild the effective plan from settings, then apply machine-profile
    /// fixtures and the single-instance policy. Also discards any stale draft.
    /// Index zero stays empty.
    const CardMap& resolve(const Settings& settings, SystemProfile profile);

    const CardMap& effectivePlan() const noexcept { return effectivePlan_; }

    struct BuildClocks { double cpu, machine, standard; };
    using BuildCard = std::function<void(int, const std::string&)>;
    /// With the worker stopped and StateAccess held: construct the resolved
    /// plan, add the profile-eligible auxiliary card, run runtime overlays,
    /// restore media against the complete topology, then retune every card.
    /// The caller owns bus clearing and per-card UI/transport wiring; it must
    /// resolve() for the same profile before calling this method.
    StorageCoordinator::RestoreSettingsResult buildResolvedPlan(
        const StateAccess& state, const Settings& settings, SystemProfile profile,
        const std::function<BuildClocks()>& clockSource, const BuildCard& buildCard,
        const std::function<void()>& runtimeOverlays = {}) const;

    /// Explicitly mutable because this is the staged editor value, not live
    /// hardware and not the effective plan used for construction.
    CardMap& draft() noexcept { return draft_; }
    const CardMap& draft() const noexcept { return draft_; }
    void resetDraft() { draft_ = effectivePlan_; }

    /// Copy the actual SlotBus topology. The caller must hold the machine
    /// state lock for the duration of this call.
    LiveSnapshot captureLive(const SlotBus& bus) const;

    static bool isMultiInstance(const std::string& cardKey) noexcept;

    /// The card key the single-instance policy DROPPED from `slot` during the
    /// last resolve(), or empty. The saved `slot_N_card` still names that
    /// card, and the effective plan does not — so a caller that persists the
    /// plan back (the shutdown writer) would silently overwrite the user's
    /// key with "". Ask here before writing an empty slot.
    const std::string& dedupCleared(int slot) const noexcept
    {
        static const std::string kNone;
        return (slot > 0 && slot < static_cast<int>(dedupCleared_.size()))
                   ? dedupCleared_[static_cast<std::size_t>(slot)] : kNone;
    }

    // ── A loaded session's slot plan (2026-11-29) ─────────────────────────
    //
    // A loaded session (docs/session-format.md) brings its OWN slot layout:
    // the machine runs it, the user's `slot_N_card` keys still describe the
    // user's machine, and the quit-time writer leaves them alone. An Apply
    // made there (Slot Config, the card shortcut menu) used to write the
    // session's WHOLE plan into those keys — plugging one SoftCard replaced
    // six slots the user never touched — because the rebuild reads its plan
    // from settings. Now the rebuild reads the staged plan through this
    // override, and the keys take only the slots the user changed.

    /// Make the next resolve() read `plan` INSTEAD of the saved slot keys
    /// (the profile's built-ins, the //c rules and the single-instance policy
    /// still apply). Held until clearPlanOverride(): the caller scopes it to
    /// one rebuild.
    void setPlanOverride(const CardMap& plan) { planOverride_ = plan; hasPlanOverride_ = true; }
    void clearPlanOverride() noexcept { hasPlanOverride_ = false; }
    bool hasPlanOverride() const noexcept { return hasPlanOverride_; }

    /// What an Apply wrote to the slot keys, and what they held before — so a
    /// refused rebuild puts back EXACTLY what was there, an absent key absent
    /// (SettingRebuild.h, `Settings::capture`).
    struct SlotKeyWrites {
        std::array<bool, 8>        written{};
        std::array<bool, 8>        wasPresent{};
        std::array<std::string, 8> was{};
        bool any() const noexcept;
        /// Restore every written key to its captured state.
        void undo(Settings& settings, const ProfileConfig& cfg) const;
    };

    /// Write the staged `draft` into the slot keys for `cfg`. Outside a
    /// session (`sessionBaseline` null) every user-editable slot is written,
    /// as Apply always did (slotKeyShouldPersist: no built-in, no
    /// force-emptied //c connector, no slot resolve() emptied on its own).
    /// In a loaded session, only the slots whose draft differs from
    /// `*sessionBaseline` — the session machine's plan before the change —
    /// are: the others keep the user's value, an absent key stays absent.
    SlotKeyWrites writeDraftKeys(Settings& settings, const ProfileConfig& cfg,
                                 const CardMap& draft,
                                 const CardMap* sessionBaseline) const;

    /// True when `cardKey` is single-instance AND some slot other than
    /// `exceptSlot` already holds it in the effective plan. The Abstraction
    /// Levels panel asks before swapping a card for its other-level twin:
    /// the swap would otherwise resolve into a de-dup that empties the OTHER
    /// slot, and that slot's saved key with it.
    bool wouldDuplicate(const std::string& cardKey, int exceptSlot) const noexcept;

private:
    CardMap effectivePlan_{};
    CardMap draft_{};
    CardMap dedupCleared_{};
    CardMap planOverride_{};
    bool    hasPlanOverride_ = false;
};

} // namespace pom2

#endif // POM2_SLOT_CONFIGURATION_COORDINATOR_H
