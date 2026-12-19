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

// CardShortcutMenu — the menu shortcuts onto the slot plan: Devices ▸
// Graphics cards, Devices ▸ Z80 / CP/M cards and Devices ▸ Sound ▸ MEGA
// Audio (and their command-palette
// rows). Which cards each offers on THIS machine, where each one goes, and
// what a click has to do. No ImGui, no machine state: the same shape and the
// same reason as `MouseGrab.h` / `KeyChord.h` — a policy inside a menu
// callback cannot be tested, and this one carries rules a test should hold.
//
// Why it exists (2026-11-28). The graphics cards were scattered: the five Le
// Chat Mauve models were one catalog key (`chatmauve`) whose model is a combo
// Slot Configuration shows only once the slot already holds the card; the
// Videoterm, UltraTerm, VidHD and E-Z Color were rows in a 40-entry slot
// picker; the RGB monitor sat among Display's colour pipelines and the Card
// Monitor switch inside its own panel. Putting a Video-7 into a //e was
// Devices ▸ Slot Configuration ▸ slot-7 combo ▸ model combo ▸ Apply, then
// Display ▸ RGB card: six clicks in three windows, knowing where to look.
// The four Z80 slot cards were in the same picker and the fifth Z80 card,
// the Premium SoftCard //e, under "Accelerators & AUX slot".
//
// From the machine's profile and its effective slot plan this decides:
//   * the choices, and why one is greyed on this machine — the SAME rules as
//     `SlotConfigurationCoordinator::resolve` and the Slot Config picker (no
//     Videoterm on a //e, no VidHD on a ][ / ][+ or a //c, only the DB-15
//     adapter on a //c, built in on the //c PAL, no slot card on a //c, a
//     ROM-gated card without its ROM);
//   * the slot a choice takes — and a slot holding another card is NEVER
//     taken silently (`AskSlot`);
//   * whether a click is a live model switch (the Chat Mauve already plugged,
//     another model: the device panel's path, no reboot) or a plug, which
//     goes through Slot Configuration's Apply (`MainWindow::applySlotChanges`).
//
// The host is `MainWindow_CardShortcuts.cpp`. Pinned by `card_shortcut_menu`.

#ifndef POM2_CARD_SHORTCUT_MENU_H
#define POM2_CARD_SHORTCUT_MENU_H

#include "SystemProfile.h"

#include <array>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace pom2 {

/// What the card puts on a monitor, and so which display control goes with
/// it: an RGB card is seen through the RGB monitor pipeline
/// (`HiResMode::ChatMauveRGB`), a card with a picture of its own through the
/// Card Monitor (`card_monitor_switch`). `None` for every other card.
enum class CardPicture { None, RgbMonitor, OwnPicture };

/// The machine a menu is drawn for. Plain values, filled by the host.
struct CardShortcutMachine {
    const ProfileConfig* cfg = nullptr;     ///< Required.
    /// The effective slot plan (MainWindow's `slotCards[]`), index 1-7.
    std::array<std::string, 8> plan{};
    /// `chatmauve_variant` as saved; empty = never set (the Féline).
    std::string chatMauveVariant;
    bool videotermRoms = true;              ///< `videotermRomsPresent()`
    bool ultratermRoms = true;              ///< an UltraTerm firmware + character set
    bool applicardRom  = true;              ///< roms/applicard_v9.bin
    /// Slot Configuration's staged edits (`pendingChangeCount`). A plug
    /// rebuilds from the saved plan and the panel re-seeds its draft from it,
    /// so staged edits are lost: the click asks first.
    int  stagedSlotChanges = 0;
};

struct CardShortcut {
    std::string id;          ///< Stable: "chatmauve.video7", "softcard"…
    std::string cardKey;     ///< Slot catalog key (`kCardTypes`).
    std::string variant;     ///< `chatmauve_variant` token; empty for other cards.
    std::string label;       ///< Menu label, ASCII-searchable ("Feline", "Video-7").
    std::string tooltip;     ///< What the card is.
    CardPicture picture = CardPicture::None;
    int  homeSlot = 0;       ///< Where it goes when free; 0 = no preference.
    /// The only slots it works in; empty = any slot.
    std::vector<int> allowedSlots;
    /// Sold for this machine. False = POM2 runs it, but no such card was made
    /// for this model (a Féline in a ][+, an RVB Graph in a //e); the menu
    /// lists those under "Other models".
    bool madeForMachine = true;
    bool builtIn = false;    ///< The profile ships it (the //c PAL's adapter).
    bool active  = false;    ///< In the plan now — and, for the Chat Mauve, this model.
    /// The slot it is in when `active`; otherwise the slot a click gives it,
    /// or -1 when every slot it can use is taken (the click asks).
    int  slot = -1;
    std::string unavailable; ///< Non-empty: greyed, and this says why.
};

bool isGraphicsCardKey(std::string_view cardKey);
bool isZ80CardKey(std::string_view cardKey);

/// Display ▸ Graphics card, in menu order: the Chat Mauve models (those made
/// for this machine first), then the cards with a picture of their own.
/// Greyed choices stay listed with their reason — seeing "VidHD (a //e
/// card)" on a ][+ teaches where it does go.
std::vector<CardShortcut> graphicsCardChoices(const CardShortcutMachine& m);

/// Sound functions provided by the MEGA Audio, individually mapped to slots.
std::vector<CardShortcut> megaAudioChoices(const CardShortcutMachine& m);

/// Devices ▸ Z80 / CP/M cards: the four Z80 slot cards. (The fifth, the
/// Premium SoftCard //e, is an aux-slot card and a setting, not a slot
/// choice: `premiumSoftCardUnavailable`.)
std::vector<CardShortcut> z80CardChoices(const CardShortcutMachine& m);

/// Why the Premium SoftCard //e cannot be fitted here; empty when it can.
/// The same gate as `SlotConfigurationCoordinator::buildResolvedPlan`: a //e
/// with slots (the card is the //e's auxiliary-slot card).
std::string premiumSoftCardUnavailable(const ProfileConfig& cfg);

/// The choice with that id in `choices`, or nullptr.
const CardShortcut* findCardShortcut(const std::vector<CardShortcut>& choices,
                                     std::string_view id);

enum class CardShortcutStep {
    Nothing,      ///< Already there: nothing to do.
    SwitchModel,  ///< The Chat Mauve is plugged; switch its model live.
    Plug,         ///< Plug into `slot` (rebuild + cold boot).
    AskSlot,      ///< Every slot it can use is taken: the user picks one to replace.
    Refused,      ///< Not on this machine; `reason` says why.
};

struct CardShortcutSlotOption {
    int         slot = 0;
    std::string occupant;    ///< Card key in that slot now.
};

struct CardShortcutPlan {
    CardShortcutStep step = CardShortcutStep::Nothing;
    int slot = -1;                                 ///< SwitchModel / Plug / Nothing.
    std::vector<CardShortcutSlotOption> options;   ///< AskSlot: home slot first.
    /// Plug / AskSlot with staged Slot Config edits: confirm before discarding.
    bool discardsStagedChanges = false;
    std::string reason;                            ///< Refused.

    /// True when the click must open the confirmation instead of acting.
    bool needsConfirm() const
    {
        return step == CardShortcutStep::AskSlot ||
               (step == CardShortcutStep::Plug && discardsStagedChanges);
    }
};

/// What a click on `c` has to do on machine `m`.
CardShortcutPlan planCardShortcut(const CardShortcut& c, const CardShortcutMachine& m);

/// The slots `c` may be given on `m`, home slot first, then 7 down to 1.
/// Never a built-in slot; never slot 3 on a //e-class machine, whose $C300
/// page is the motherboard's (Slot Configuration flags a card there in red);
/// only `allowedSlots` when it is set; only the DB-15 (slot 7) on a //c, and
/// only for the Chat Mauve.
std::vector<int> cardShortcutSlots(const CardShortcut& c, const CardShortcutMachine& m);

/// The plan with `cardKey` in `slot` — the draft handed to Slot
/// Configuration's Apply. An empty `cardKey` unplugs.
std::array<std::string, 8> cardShortcutDraft(const std::array<std::string, 8>& plan,
                                             int slot, const std::string& cardKey);

/// A card the user may unplug from a shortcut menu.
struct CardShortcutRemoval {
    int         slot = 0;
    std::string cardKey;
    std::string label;
};

// Menu clicks and palette commands use the same host dispatcher.
struct CardMonitorChoice { int position; };
struct PremiumSoftCardToggle {};
struct InspectMegaAudio { int slot; };
using CardShortcutAction = std::variant<CardShortcut, CardShortcutRemoval, CardMonitorChoice,
                                        PremiumSoftCardToggle, InspectMegaAudio>;

struct CardShortcutConfirm {
    CardShortcut choice;
    CardShortcutPlan plan;
    int removeSlot = -1;
    std::string removeKey;

    bool removal() const { return removeSlot > 0; }
    bool pending() const { return removal() || plan.needsConfirm(); }
    bool stillHolds(const CardShortcutMachine& now) const;
};

/// Every graphics / Z80 card in the plan that is not a built-in of the profile.
std::vector<CardShortcutRemoval> graphicsCardRemovals(const CardShortcutMachine& m);
std::vector<CardShortcutRemoval> z80CardRemovals(const CardShortcutMachine& m);

/// True when the plan holds a card with a picture of its own (the Card
/// Monitor switch has something to switch).
bool planHasOwnPictureCard(const CardShortcutMachine& m);

/// The confirmation was opened for choice `id` with `planAtOpen`: true while
/// a click would still do exactly that on `now`. The modal stays open across
/// frames, and a session load (File, a drop, the AI server's /session/load)
/// or a profile switch can rebuild the machine under it; acting on the old
/// plan then plugged the old machine's card into the new one's keys — a
/// //e's UltraTerm written into a //c's `iic_rgb_adapter`, its DB-15 adapter
/// gone (bug hunt 2026-11-29). `discardsStagedChanges` is not compared: the
/// question already says what is discarded, from the live count.
bool cardShortcutPlanStillHolds(std::string_view id, const CardShortcutPlan& planAtOpen,
                                const CardShortcutMachine& now);
/// The same for a removal: `slot` still holds `cardKey`, removable on `now`.
bool cardShortcutRemovalStillHolds(const CardShortcutMachine& now, int slot,
                                   std::string_view cardKey);

/// True when the RGB card (`chatmauve`) is in `before` and not in `after`:
/// the RGB monitor has lost its card — a removal, or another card plugged
/// over it from the "which slot?" question.
bool rgbCardLeavesPlan(const std::array<std::string, 8>& before,
                       const std::array<std::string, 8>& after);

}  // namespace pom2

#endif  // POM2_CARD_SHORTCUT_MENU_H
