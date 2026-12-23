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

#include "MainWindow.h"
#include "SlotCardPicker.h"
#include "FilePathPicker.h"
#include "IconsFontAwesome6.h"
#include "LeChatMauveCard.h"
#include "Pom2Theme.h"
#include "Settings.h"
#include "SlotCardCatalog.h"
#include "SlotCardFactory.h"
#include "SlotConfigurationCoordinator.h"
#include "SystemProfile.h"
#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <utility>

void MainWindow::renderSlotConfigPanel()
{
    if (!show(pom2::PanelId::SlotConfig)) return;
    slotConfigHiddenByProfile_ = false;   // shown by hand: the user's again, not the profile's

    // 880 px was sized for two columns; one column needs about half that.
    ImGui::SetNextWindowSize(ImVec2(520, 460), ImGuiCond_FirstUseEver);
    // Brought back by a profile switch, the tab returns to its group WITHOUT
    // coming to the front: the user did not ask to look at it.
    const ImGuiWindowFlags quiet = slotConfigQuietFrames_ > 0 ? ImGuiWindowFlags_NoFocusOnAppearing : 0;
    if (slotConfigQuietFrames_ > 0) --slotConfigQuietFrames_;
    if (!ImGui::Begin("Slot Configuration", &show(pom2::PanelId::SlotConfig), quiet)) {
        ImGui::End();
        return;
    }

    // This window is ONE interaction model: staged. It used to carry the media
    // column too, and the two models sat side by side with nothing but a
    // banner to tell them apart — Apply / Revert at the bottom of the left
    // child read as governing the whole window, so mounting a disk on the
    // right and hitting Revert on the left looked like it should undo the
    // mount. The media half now lives in its own window (Devices → Internal
    // Disks & Media), which is what makes Apply / Revert unambiguous.
    ImGui::TextWrapped(
        "Assign a card to each expansion slot. Changes are staged until you "
        "Apply — that restarts the emulator. Mounting media is a separate "
        "window: Devices \xe2\x86\x92 Storage \xe2\x86\x92 Internal Disks & Media.");
    ImGui::Spacing();

    const auto& profileCfg = pom2::profileConfig(activeProfile);

    ImGui::BeginChild("##slotassign", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Borders);
    {
        // The window is built from THIS machine's connector inventory
        // (SlotConnectors.h), not from a fixed list of seven slots. Rendering
        // "Slot 1".."Slot 7" on a //c named seven controls that do not exist
        // on the hardware: five were greyed built-ins, one offered a rear
        // adapter under a slot number, and on a //c PAL the last one was dead
        // in every direction. A row exists here only if the connector exists.
        if (!connectorLayoutValid_ || connectorLayoutProfile_ != activeProfile) {
            connectorLayout_        = pom2::buildConnectorLayout(profileCfg);
            connectorLayoutProfile_ = activeProfile;
            connectorLayoutValid_   = true;
        }

        // Label column, measured off the rows that actually HAVE a control.
        // Measuring every label instead let a row carrying no control at all
        // — "Game port (DB-9 + 16-pin)" — set the indent for "Slot 1", so on
        // a docked panel half of every slot row was empty gutter and the
        // combos were clipped to "Mockingboard C (So". Text-only rows are
        // laid out below without this column, so they no longer pay for it
        // or charge anyone else for it.
        float slotGutter = ImGui::CalcTextSize("AUX memory").x;
        for (const auto& section : connectorLayout_)
            for (const auto& row : section.rows) {
                const bool carriesControl =
                    row.slot >= 0 || row.kind == pom2::ConnectorKind::AuxMemory;
                if (!carriesControl) continue;
                slotGutter = std::max(slotGutter,
                                      ImGui::CalcTextSize(row.label.c_str()).x);
            }
        slotGutter += ImGui::GetStyle().ItemSpacing.x * 2.0f;
        // …and capped: a //c's "Serial port 1 (printer, DIN-5)" is long
        // enough to leave a narrow dock with no room for the picker at all.
        // Past 45 % of the width the label wraps under its own control
        // rather than squeezing it.
        slotGutter = std::min(slotGutter,
                              ImGui::GetContentRegionAvail().x * 0.45f);
        auto slotLabel = [slotGutter](const char* text) {
            ImGui::TextUnformatted(text);
            ImGui::SameLine(slotGutter);
            ImGui::SetNextItemWidth(-FLT_MIN);
        };

        // The staged editor value lives in the coordinator, not in a
        // function-local `static`: it is one of the three slot maps, and the
        // one that must NOT be confused with either the effective plan or the
        // live bus. Re-seeded from the plan whenever a profile switch or a
        // settings restart rebuilt it — slotDraftInited_ is reset by both for
        // exactly that purpose, which a `static bool` here could never observe.
        auto& draft = slotConfigCoordinator_->draft();
        if (!slotDraftInited_) {
            slotConfigCoordinator_->resetDraft();
            // EMPTY means "no staged variant change", not "Féline". It used
            // to be seeded with the setting's value once and then compared
            // against the live setting every frame — but the Le Chat Mauve
            // device panel writes `chatmauve_variant` LIVE, so any change made
            // there turned into a phantom "1 staged change" here, and Apply
            // wrote the stale draft back over it. The sentinel makes "the
            // user picked a model in THIS panel" the only thing that stages.
            chatMauveVariantDraft_.clear();
            // Same sentinel discipline for the aux-memory row, and the same
            // reason it must be reset HERE: since the RamWorks size became a
            // STAGED choice rather than an immediate one, a draft left over
            // from the previous machine kept counting in `pendingChangeCount`
            // — which has no iieMode gate — on profiles whose connector
            // layout contains no AuxMemory row at all (a ][+, and every
            // //c-class layout). The panel then badged "1 staged change"
            // pointing at no row, with Apply armed: pressing it wrote
            // `ramworks_banks` for a machine that cannot show it and
            // cold-booted, wiping RAM.
            ramWorksDraft_ = -1;
            videotermRomDraft_ = {};
            slotDraftInited_ = true;
        }
        const std::string cmVariantLive =
            settings->getString("chatmauve_variant", "feline");
        const std::string cmVariantEff =
            chatMauveVariantDraft_.empty() ? cmVariantLive
                                           : chatMauveVariantDraft_;

        const bool mouseAvailable = pom2::mouseRomsPresent();

        for (const auto& section : connectorLayout_) {
            ImGui::SeparatorText(section.title.c_str());
            if (!section.blurb.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text,
                                      ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("%s", section.blurb.c_str());
                ImGui::PopStyleColor();
                ImGui::Spacing();
            }

            for (const auto& row : section.rows) {
                const int s = row.slot;
                const bool builtIn =
                    (s >= 1 && s <= 7) &&
                    profileCfg.builtInSlots[static_cast<std::size_t>(s)].has_value();

                // ── A connector whose card is soldered on ────────────────
                // Read-only whatever its kind: the //c's serial ports are
                // ports you plug a cable into, but the 6551 behind them is
                // not a card you can swap.
                if (builtIn) {
                    const auto& bis =
                        *profileCfg.builtInSlots[static_cast<std::size_t>(s)];
                    draft[s] = bis.cardKey;
                    char preview[128];
                    std::snprintf(preview, sizeof(preview), "%s — %s",
                                  pom2::cardLabelForKey(bis.cardKey),
                                  row.note.empty() ? bis.label.c_str()
                                                   : row.note.c_str());
                    ImGui::BeginDisabled(true);
                    slotLabel(row.label.c_str());
                    ImGui::TextUnformatted(preview);
                    ImGui::EndDisabled();
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip("Built into %s — cannot be changed.",
                                          std::string(profileCfg.displayName).c_str());
                    continue;
                }

                switch (row.kind) {
                case pom2::ConnectorKind::AuxSlot:
                    // One wrapped line: no control, so no column. Forcing it
                    // into the label gutter clipped "Extended 80-Column Card
                    // (built-in, $C300 firmware)" at the panel edge.
                    ImGui::BeginDisabled(true);
                    ImGui::TextWrapped("%s — %s", row.label.c_str(),
                                       row.note.c_str());
                    ImGui::EndDisabled();
                    continue;

                case pom2::ConnectorKind::AuxMemory: {
                    // RamWorks III aux size. //c-class never reaches here:
                    // those profiles force 1 bank back on (applyProfile step
                    // 4), so a picker there would be a dead control.
                    struct RwTier { int banks; const char* label; };
                    static constexpr RwTier kRwTiers[] = {
                        {   1, "64 KB (stock //e — no RamWorks)" },
                        {   4, "256 KB RamWorks" },
                        {   8, "512 KB RamWorks" },
                        {  16, "1 MB RamWorks" },
                        {  48, "3 MB RamWorks (1 MB + 2 Meg expander)" },
                        { 128, "8 MB RamWorks III" },
                    };
                    // STAGED, like every other row in this window
                    // (2026-09-12). It used to write the setting and cold-boot
                    // the machine the instant you picked a size: the one
                    // immediate control in a staged window, directly above an
                    // Apply button that did not count it — so the window both
                    // claimed nothing had happened and had already wiped RAM.
                    const int liveBanks = settings->getInt("ramworks_banks", 1);
                    const int curBanks  =
                        (ramWorksDraft_ >= 0) ? ramWorksDraft_ : liveBanks;
                    const char* curLabel = kRwTiers[0].label;
                    for (const auto& t : kRwTiers)
                        if (t.banks == curBanks) curLabel = t.label;
                    if (curBanks != liveBanks) {
                        ImGui::PushStyleColor(ImGuiCol_Text,
                            ImGui::ColorConvertU32ToFloat4(pom2::palette().accent));
                        ImGui::TextUnformatted(ICON_FA_CIRCLE_DOT);
                        ImGui::PopStyleColor();
                        if (ImGui::IsItemHovered()) {
                            const char* wasLabel = kRwTiers[0].label;
                            for (const auto& t : kRwTiers)
                                if (t.banks == liveBanks) wasLabel = t.label;
                            ImGui::SetTooltip("Staged. Currently: %s", wasLabel);
                        }
                        ImGui::SameLine(0.0f, 0.0f);
                    }
                    slotLabel(row.label.c_str());
                    // One auxiliary slot: with the Premium SoftCard //e in it
                    // there is no RamWorks (Memory::setAuxSlotPort forces one
                    // bank), so the picker would be a dead control.
                    const bool auxSlotTaken = settings->getBool("premium_softcard", false);
                    ImGui::SetNextItemWidth(320.0f);
                    ImGui::BeginDisabled(auxSlotTaken);
                    if (ImGui::BeginCombo("##ramworks", auxSlotTaken
                            ? "64 KB (Premium SoftCard //e in the aux slot)" : curLabel)) {
                        for (const auto& t : kRwTiers)
                            if (ImGui::Selectable(t.label, t.banks == curBanks))
                                ramWorksDraft_ = t.banks;
                        ImGui::EndCombo();
                    }
                    ImGui::EndDisabled();
                    if (auxSlotTaken && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip(
                            "The Premium SoftCard //e occupies the auxiliary slot:\n"
                            "no RamWorks beside it (Devices -> Z80 / CP/M cards to remove it).");
                    else if (ImGui::IsItemHovered())
                        ImGui::SetTooltip(
                            "RamWorks III bank-switched aux RAM ($C071/3/5/7).\n"
                            "Staged: it lands on Apply, which COLD-BOOTS the\n"
                            "machine.\n"
                            "A rewind snapshot only loads back into a machine\n"
                            "with the same aux size.");
                    continue;
                }

                default: break;
                }

                // A port that carries no card at all (game port, cassette):
                // say what it is and where its device lives.
                if (s < 0) {
                    // Same reason as the AUX slot above: label and note on one
                    // wrapped line. "Game port (DB-9 + 16-pin)" plus
                    // "Paddles / joystick — Devices -> Joystick" does not fit
                    // a two-column row in a docked panel, and the note was the
                    // half that fell off the right edge.
                    ImGui::BeginDisabled(true);
                    ImGui::TextWrapped("%s — %s", row.label.c_str(),
                                       row.note.c_str());
                    ImGui::EndDisabled();
                    continue;
                }

                pom2::slots::drawCardPicker(row, profileCfg, slotGutter, slotCards[s], draft[s],
                                            pom2::slots::duplicate(profileCfg, draft, s), mouseAvailable);

                // Which Chat Mauve: the family is ONE catalog key, the model
                // is the `chatmauve_variant` card setting. Not offered on a
                // //c-class machine — there the DB-15 connector fixes it.
                if (draft[s] == "chatmauve") {
                    if (profileCfg.noPhysicalSlots) {
                        slotLabel("");
                        ImGui::TextDisabled(
                            "model: Adaptateur IIc — fixed by the DB-15 connector");
                    } else {
                        using CmVariant = LeChatMauveCard::Variant;
                        CmVariant cur;
                        if (!LeChatMauveCard::parseVariant(cmVariantEff, cur))
                            cur = CmVariant::Feline;
                        slotLabel("  model");
                        char cmId[24];
                        std::snprintf(cmId, sizeof(cmId), "##cmvariant%d", s);
                        if (ImGui::BeginCombo(cmId,
                                              LeChatMauveCard::variantLabel(cur))) {
                            for (int vi = 0; vi < LeChatMauveCard::kVariantCount; ++vi) {
                                const auto v = static_cast<CmVariant>(vi);
                                // Shown disabled with its reason, not hidden:
                                // the model exists, and the row says where it
                                // goes (same as the card shortcut menu's
                                // "slot 7 only").
                                const bool fits = LeChatMauveCard::variantFitsSlot(v, s);
                                ImGui::BeginDisabled(!fits);
                                if (ImGui::Selectable(LeChatMauveCard::variantLabel(v),
                                                      v == cur))
                                    chatMauveVariantDraft_ =
                                        LeChatMauveCard::variantKey(v);
                                ImGui::EndDisabled();
                                if (!fits &&
                                    ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                                    ImGui::SetTooltip(
                                        "Slot %d only: the RVB Graph takes SYNC and COLOR REF\n"
                                        "from slot 7, and programs write its registers there\n"
                                        "($C0F0, $C70F-$C73F). Put the card in slot 7 first.",
                                        LeChatMauveCard::kRvbGraphSlot);
                            }
                            ImGui::EndCombo();
                        }
                        // A configuration saved before the refusal: say what
                        // the plug does with it (LeChatMauveCard::variantForSlot).
                        const bool cmMisplaced = !LeChatMauveCard::variantFitsSlot(cur, s);
                        if (cmMisplaced) {
                            ImGui::SameLine();
                            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f),
                                               "(slot 7 only — runs as the %s here)",
                                               LeChatMauveCard::variantLabel(
                                                   LeChatMauveCard::variantForSlot(cur, s)));
                        }
                        if (!cmMisplaced && ImGui::IsItemHovered())
                            ImGui::SetTooltip(
                                "Which registers exist and which modes fall back.\n"
                                "Feline / Adaptateur //c: mixed DHGR (Extasie, Arlequin).\n"
                                "Eve: $C0B0-$C0BF, TXT16/CP280/COL280 — NO mixed mode.\n"
                                "Video-7: 160-wide chunky, F/B text.\n"
                                "RVB Graph (II/II+): text colour, C0-C3/B0-B3 HGR colours, dotted lines.");
                    }
                }

                if (s == 3 && draft[s] == "videoterm") {
                    constexpr const char* labels[] = {
                        "Primary character ROM", "Alternate character ROM"
                    };
                    for (std::size_t socket = 0; socket < videotermRomDraft_.size(); ++socket) {
                        const auto saved = settings->getString(
                            pom2::kVideotermCharacterRomKeys[socket], "");
                        auto& staged = videotermRomDraft_[socket];
                        auto path = staged.value_or(saved);
                        ImGui::PushID(labels[socket]);
                        ImGui::TextUnformatted(labels[socket]);
                        const float browseWidth = pom2::nativeFileDialogAvailable()
                            ? ImGui::CalcTextSize("Browse...").x +
                              2 * ImGui::GetStyle().FramePadding.x +
                              ImGui::GetStyle().ItemSpacing.x : 0.0f;
                        ImGui::SetNextItemWidth(std::max(80.0f,
                            ImGui::GetContentRegionAvail().x - browseWidth));
                        pom2::filePathInput("##rom", path);
                        ImGui::SetItemTooltip("Use a raw 2 KiB ROM. Clear the path to use the stock set.");
                        pom2::browseFilePath(false, labels[socket], "bin,rom", path);
                        if (path == saved) staged.reset();
                        else staged = std::move(path);
                        ImGui::PopID();
                    }
                }
            }
            ImGui::Spacing();
        }
        ImGui::Spacing();
        ImGui::Separator();

        if (mouseAvailable) {
            ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f),
                               "Mouse ROMs found.");
        } else {
            ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.4f, 1.0f),
                               "Mouse ROMs missing — Mouse Interface disabled. "
                               "Add roms/mouse_341-0270-c.bin + "
                               "roms/mouse_341-0269.bin.");
        }
        if (!mouseRomStatus.empty())
            ImGui::TextWrapped("Mouse: %s", mouseRomStatus.c_str());

        ImGui::Spacing();
        // Re-evaluate the completed draft, including a selection made this frame.
        bool anyDuplicate = false;
        for (int slot = 1; slot <= 7; ++slot)
            anyDuplicate |= pom2::slots::duplicate(profileCfg, draft, slot);
        if (anyDuplicate) {
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
                               "One card type per slot — fix duplicates.");
        }

        // How many user-editable slots differ from what is actually plugged.
        // Built-in slots are force-fed into the draft by the rows above, so
        // they can never count as pending.
        // Built-ins never count, the two sentinels mean "nothing staged", and
        // a //c never stages the Chat Mauve model — all of it in one testable
        // place (`SlotConnectors.h`), pinned by `slot_connectors`.
        const int pending = stagedSlotChangeCount();

        if (pending > 0) {
            ImGui::TextColored(
                ImGui::ColorConvertU32ToFloat4(pom2::palette().accent),
                ICON_FA_CIRCLE_DOT " %d staged change%s — not applied yet",
                pending, pending == 1 ? "" : "s");
        } else {
            ImGui::TextDisabled("No staged changes.");
        }

        // Apply is disabled with nothing staged: a button that restarts the
        // emulator should never be a no-op the user can hit by reflex.
        ImGui::BeginDisabled(anyDuplicate || pending == 0);
        char applyLabel[64];
        std::snprintf(applyLabel, sizeof(applyLabel),
                      pending > 0 ? "Apply %d change%s (cold-boots the machine)"
                                  : "Apply (cold-boots the machine)",
                      pending, pending == 1 ? "" : "s");
        if (ImGui::Button(applyLabel)) {
            // The whole transaction — persist only the user-editable slots,
            // rebuild, put every key back exactly as it was on a refusal —
            // lives in `applySlotChanges` (MainWindow_SlotChanges.cpp), so
            // Devices ▸ Graphics cards plugs through the very same path.
            (void)applySlotChanges(draft, chatMauveVariantDraft_, ramWorksDraft_, videotermRomDraft_);
        }
        ImGui::EndDisabled();
        if (pending > 0 && ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Cold-boots the emulated machine with the new cards —\n"
                "RAM is wiped, exactly as if you had powered it off,\n"
                "swapped the cards and powered it back on. Anything\n"
                "running or loaded in memory is gone.\n"
                "Mounted media is preserved where the card still exists.\n"
                "Only affects the slot list above — anything mounted from\n"
                "Internal Disks & Media has already taken effect.");
        ImGui::SameLine();
        ImGui::BeginDisabled(pending == 0);
        if (ImGui::Button("Revert")) {
            slotConfigCoordinator_->resetDraft();
            chatMauveVariantDraft_.clear();
            ramWorksDraft_ = -1;
            videotermRomDraft_ = {};
        }
        ImGui::EndDisabled();
        if (pending > 0 && ImGui::IsItemHovered())
            ImGui::SetTooltip("Discard the %d staged slot change%s.\n"
                              "Does not touch mounted media.",
                              pending, pending == 1 ? "" : "s");
    }
    ImGui::EndChild();

    ImGui::End();
}
