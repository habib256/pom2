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

// MainWindow_RomOffer — first-launch offer and on-screen firmware recovery.
//
// A desktop package carries no firmware at all (packaging/bundle.manifest:
// every dump is copyrighted); they are fetched — POM2's archive.org archive,
// RetroBIOS as the fallback — by ROM Status → Download missing. A new user does not know that panel exists,
// so the desktop build asks ONCE: the first launch that finds catalogued dumps
// missing opens this modal, and either answer sets `rom_download_offered`.
// "Download" opens ROM Status and starts its fetch there, so progress, cancel
// and the outcome live where the user will look for them again. Never in the
// browser build (no helper processes, no fetch) and never in a settings-read-
// only (kiosk) session, which could not remember the answer.

#include "MainWindow.h"

#include "IconsFontAwesome6.h"
#include "AudioCoordinator.h"
#include "EmulationController.h"
#include "JoystickInput.h"
#include "MediaSource.h"
#include "Memory.h"
#include "ResourcePaths.h"
#include "SystemProfile.h"
#include "Logger.h"
#include "PanelCatalog.h"
#include "PersistentModal.h"
#include "RomFetch.h"
#include "RomOfferText.h"
#include "romstatus/RomStatus_ImGui.h"
#include "Settings.h"

#include "imgui.h"
#include "Utf8Path.h"

#include <algorithm>
#include <optional>
#include <string>

#ifndef __EMSCRIPTEN__
namespace {
constexpr const char* kRomOfferTitle = "Download the Apple II ROMs?";
}
#endif

void MainWindow::renderRomDownloadOffer()
{
#ifdef __EMSCRIPTEN__
    return;
#else
    finishRomDownload();
    if (!romOfferChecked_) {
        // First frame, not the constructor: main() turns kiosk on after
        // constructing the window, and a kiosk run must not be asked.
        romOfferChecked_ = true;
        if (!settings || settingsReadOnly() ||
            settings->getBool("rom_download_offered", false))
            return;
        // The same planner the button runs: missing, or present but not
        // the dump POM2 vouches for. A full tree (a source build) is never
        // asked, and is asked later if dumps go missing.
        romOfferMissing_ = static_cast<int>(pom2::romsToFetch().size());
        if (romOfferMissing_ == 0) return;
        pom2::log().info("ROM", "first-launch offer: " +
                         std::to_string(romOfferMissing_) +
                         " catalogued dumps are not installed; a download "
                         "would go to " + pom2::utf8(pom2::writableRomsDir()));
        romOfferPending_ = true;
    }
    // Re-opened until answered: a window focused during the first frames
    // closed it before it was drawn (PersistentModal.h).
    pom2::keepModalRequested(kRomOfferTitle, romOfferPending_);
    if (!ImGui::BeginPopupModal(kRomOfferTitle, nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize))
        return;
    romOfferFrame_ = ImGui::GetFrameCount();
    if (!romOfferPending_) {   // withdrawn: a ROM of the user's own started the machine
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }

    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
    // The catalogue's size and what is missing: an upgrade that grew the
    // catalogue asks a user whose machines all boot (RomOfferText.h).
    static const int known = static_cast<int>(std::count_if(
        pom2::romFetchCatalog().begin(), pom2::romFetchCatalog().end(),
        [](const pom2::RomFetchEntry& e) { return pom2::romDownloadable(e); }));
    ImGui::TextWrapped("%s", pom2::romOfferSummary(romOfferMissing_, known).c_str());
    ImGui::Spacing();
    ImGui::TextWrapped(
        "They can be downloaded now from POM2's ROM archive on archive.org, "
        "with the RetroBIOS collection (github.com/Abdess/retrobios) as a "
        "fallback. Every file is checked against its SHA-256 before it is "
        "installed.");
    ImGui::TextDisabled("Saving into: %s", pom2::displayPath(pom2::writableRomsDir()).c_str());
    if (const std::string& disk = diskWaitingForRom_.source(); !disk.empty())
        ImGui::TextWrapped("%s starts once they are installed.", pom2::mediaDisplayName(disk).c_str());
    ImGui::Spacing();
    ImGui::TextDisabled("Your own dumps: drop them onto this window.");
    ImGui::TextDisabled("Later: Help \xe2\x96\xb8 ROM Status \xe2\x96\xb8 Download missing ROMs.");
    ImGui::PopTextWrapPos();
    ImGui::Separator();

    auto remember = [this] {
        romOfferPending_ = false;
        settings->setBool("rom_download_offered", true);
        settings->save();
    };
    if (ImGui::Button(ICON_FA_DOWNLOAD " Download", ImVec2(160, 0))) {
        openRomSetup(true);   // answers it: romOfferPending_ = false
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Not now", ImVec2(160, 0))) {
        remember();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
#endif
}

pom2::RomStatus_ImGui& MainWindow::ensureRomStatusPanel()
{
    if (!romStatusPanel) {
        romStatusPanel = std::make_unique<pom2::RomStatus_ImGui>();
        romStatusPanel->setRescanListener([this] { romsMayHaveChanged(); });
    }
    return *romStatusPanel;
}

void MainWindow::romsMayHaveChanged()
{
    // Firmware is read at a profile switch (reloadMissingFirmware covers the
    // running machine's); the SSI 263 table was the one dump read once per
    // process, so an import stayed unusable until a restart.
    if (audioCoordinator_ && settings) audioCoordinator_->refreshSsi263Voice(*settings);
}

void MainWindow::openRomSetup(bool download)
{
    // Panels are not rendered in kiosk mode. Leave it before opening setup;
    // the session's settings-read-only policy remains in force.
    if (kioskMode()) toggleKioskMode();
    ensureRomStatusPanel();
    bool& shown = show(pom2::PanelId::RomStatus);
    if (!download || !shown) romPanelForDownload_ = download;
    shown = true;
    if (download) {
        // An explicit screen-button click also answers the first-launch offer.
        romOfferChecked_ = true;
        romOfferPending_ = false;
        if (settings && !settingsReadOnly() &&
            !settings->getBool("rom_download_offered", false)) {
            settings->setBool("rom_download_offered", true);
            settings->save();
        }
        romStatusPanel->startDownload();
    }
}

void MainWindow::finishRomDownload()
{
    bootDiskThatWaited();
    if (!romStatusPanel) return;
    // A ROM the user gave starts a machine that had none, as a download does.
    if (romStatusPanel->takeImported()) startMachineAfterRomImport();
    const auto done = romStatusPanel->takeFinishedDownload();
    if (!done) return;
    const pom2::RomDownloadEnd end = pom2::romDownloadEnd(
        romLoaded_, done->saved, done->complete, romPanelForDownload_);
    romPanelForDownload_ = false;
    if (end.startMachine) reloadMissingFirmware();
    if (!end.startMachine || !romLoaded_) {
        // Firmware is read when a machine is switched to, not here.
        if (!romLoaded_ && done->saved > 0)
            romStatusPanel->appendToSummary(" No machine's own ROM was among them: try the download again.");
        else if (done->saved > 0)
            romStatusPanel->appendToSummary(" Pick a machine in Machine \xe2\x96\xb8 Profile "
                                            "(or restart) to use them.");
        return;
    }
    const std::string name(pom2::profileConfig(activeProfile).displayName);
    pom2::log().info("ROM", "download finished: started " + name);
    romStatusPanel->appendToSummary(" Started " + name + ".");
    tapeStatusMessage = "ROMs installed: " + name + " started. Machine \xe2\x96\xb8 Profile has the others.";
    tapeStatusUntil   = lastFrameTime + 8.0;
    if (end.closePanel) show(pom2::PanelId::RomStatus) = false;
}

pom2::SystemProfile MainWindow::profileAwaitingRom() const
{
    if (launchProfile_) return *launchProfile_;
    if (activeProfile != pom2::SystemProfile::AppleIIPlus) return activeProfile;
    const std::string saved = settings ? settings->getString("system_profile", "") : std::string();
    return saved.empty() ? pom2::SystemProfile::AppleIIePAL : pom2::profileFromKey(saved);
}

void MainWindow::startMachineAfterRomImport()
{
    if (romLoaded_) return;
    reloadMissingFirmware();
    if (!romLoaded_) return;   // no main ROM among them: the notice stays
    // Its count is stale and it stood over the running machine. Not recorded
    // as answered: the next launch offers what is still missing.
    romOfferPending_ = false;
    tapeStatusMessage = "ROM installed: " +
        std::string(pom2::profileConfig(activeProfile).displayName) + " started.";
    tapeStatusUntil = lastFrameTime + 8.0;
}

void MainWindow::bootDiskThatWaited()
{
    const std::string disk = diskWaitingForRom_.take(romLoaded_);
    if (disk.empty()) return;
    std::string error;
    if (insertAndBootImage(disk, error)) {
        // It opened by itself for want of a ROM, and floats over the screen
        // the disk now starts on. Help has it.
        show(pom2::PanelId::Welcome) = false;
        tapeStatusMessage = "Booted: " + pom2::mediaDisplayName(disk);
        tapeStatusUntil   = lastFrameTime + 8.0;
        pom2::log().info("ROM", "ROM installed: booted the disk asked for before it: " + disk);
    } else {
        pom2::log().warn("ROM", "the disk asked for before the ROM did not start: " + error);
        showDiskRefusal(disk, error);
    }
}

void MainWindow::reportLaunchDiskRefusal(const std::string& path, const std::string& why)
{
    // Not held: a missing file, or not a disk. The empty screen has no name to show.
    if (romLoaded_ || diskWaitingForRom_.source().empty()) showDiskRefusal(path, why);
}

void MainWindow::reloadMissingFirmware()
{
    // "Loads", not "exists" — the real loader's staging step, no lock held.
    const auto mainRomLoads = [](const std::string& candidate) {
        Memory::AppleIIRomImage image;
        std::string error;
        return Memory::prepareAppleIIRom(candidate.c_str(), image, error);
    };
    const auto profileRomLoads = [&](pom2::SystemProfile p) {
        return !pom2::findFirstResourceThat(
            pom2::profileConfig(p).romProbeOrder, mainRomLoads).empty();
    };

    // No main ROM is loaded: the machine on screen is whatever a ROM-less
    // start fell back to (a bare ][+), not the one this install will be at
    // its next launch. Reloading that profile's main ROM alone — what this
    // did — gave a ][+ with no character ROM and none of the ROM-gated cards,
    // right after a download whose next launch is a //e Enhanced PAL with
    // the full slot map (bug hunt 2026-11-18 round 2). So resolve the
    // machine the way the constructor does — the saved `system_profile`
    // when there is one and its firmware loads, else the default order
    // (pom2::defaultProfileForRoms) — and run the full profile switch: ROM,
    // character ROM, slots, video standard. A restore, not a choice, so
    // nothing is persisted.
    if (!romLoaded_) {
        std::optional<pom2::SystemProfile> target;
        // The command line named the machine (`--ii-plus`, `--preset`): that
        // one or none — a session asked to be a ][+ does not come up a //e
        // because the download also brought the //e's firmware.
        if (launchProfile_ && profileRomLoads(*launchProfile_)) target = launchProfile_;
        const std::string saved = (launchProfile_ || !settings)
            ? std::string() : settings->getString("system_profile", "");
        if (!saved.empty()) {
            const pom2::SystemProfile p = pom2::profileFromKey(saved);
            if (profileRomLoads(p)) target = p;
        }
        // A profile other than the ROM-less fallback was put there on
        // purpose (a session, a failed Reload ROM): keep it if it can
        // be loaded now.
        if (!target && !launchProfile_ &&
            activeProfile != pom2::SystemProfile::AppleIIPlus &&
            profileRomLoads(activeProfile))
            target = activeProfile;
        if (!target && !launchProfile_)
            target = pom2::defaultProfileForRoms(profileRomLoads);
        if (target) {
            restoringSavedProfile_ = true;
            applyProfile(*target);
            restoringSavedProfile_ = false;
            // A refusal (a card that could not save its disk) is reported by
            // applyProfile on the status line; say so here too, where the
            // user is looking.
            if (!romLoaded_) romStatus = "Reload refused — see the status line";
            return;
        }
        // The command line's machine or none: never the ][+ fallback's ROM.
        if (launchProfile_ && *launchProfile_ != activeProfile) {
            romStatus = "No ROM for " + std::string(pom2::profileConfig(*launchProfile_).displayName);
            return;
        }
        // Nothing loads: fall through for the loader's own error text.
    }

    // First candidate that loads; when none does, the first that exists (or
    // the last path tried) so the message names a real file.
    std::string path = pom2::findFirstResourceThat(
        pom2::profileConfig(activeProfile).romProbeOrder, mainRomLoads);
    if (path.empty())
        path = pom2::findFirstResource(pom2::profileConfig(activeProfile).romProbeOrder);
    if (path.empty()) path = romPath;
    // Stage the bytes unlocked, then install the SAME bytes under the lock.
    // No second file open or filesystem probe can stall the CPU/UI here.
    Memory::AppleIIRomImage image;
    std::string error;
    if (!Memory::prepareAppleIIRom(path.c_str(), image, error)) {
        romStatus = error;
        return;
    }
    bool loaded;
    {
        auto state = controller->lockState();
        loaded = state.memory().loadAppleIIRom(
            image, pom2::profileUsesLowerRomHalf(activeProfile));
        if (!loaded) error = state.memory().getLastError();
    }
    if (!loaded) {
        romStatus = error;
        return;
    }
    romPath = path;
    romLoaded_ = true;
    romStatus = "loaded: " + path;
    controller->hardReset();
}

void MainWindow::renderMissingFirmwareNotice()
{
    const auto& profile = pom2::profileConfig(profileAwaitingRom());
    // A child remains part of the screen's dock/window ordering, unlike a
    // top-level overlay that would cover menus. It scrolls on small screens.
    if (ImGui::BeginChild("##missingFirmware", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
        ImGui::TextUnformatted("Firmware missing");
        ImGui::TextWrapped("%.*s", static_cast<int>(profile.displayName.size()),
                           profile.displayName.data());
        ImGui::Spacing();
        if (const std::string& disk = diskWaitingForRom_.source(); !disk.empty()) {
            ImGui::TextWrapped("%s starts once the ROM is installed.",
                               pom2::mediaDisplayName(disk).c_str());
            if (!kioskMode() && ImGui::Button("Do not start this disk")) diskWaitingForRom_.forget();
        }
        if (kioskMode()) {
            ImGui::TextWrapped("This machine needs a system ROM before it can start.");
#ifndef __EMSCRIPTEN__
            // A kiosk may have a keyboard or a gamepad and no mouse, and the
            // setup panel needs one: the download runs from here.
            if (romStatusPanel && romStatusPanel->downloadRunning()) {
                ImGui::TextWrapped("Downloading ROMs: %s", romStatusPanel->downloadLine().c_str());
            } else {
                const bool key = !kiosk_.open() &&
                    !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
                    ((!ImGui::GetIO().KeyAlt && ImGui::IsKeyPressed(ImGuiKey_Enter, false)) ||
                     (joystick && joystick->uiNav().confirm));
                ImGui::TextWrapped("Enter or the gamepad's A button downloads the missing ROMs.");
                if (ImGui::Button("Download missing ROMs") || key) ensureRomStatusPanel().startDownload();
                if (romStatusPanel) ImGui::TextWrapped("%s", romStatusPanel->downloadLine().c_str());
            }
#endif
            if (ImGui::Button("Open firmware setup")) openRomSetup(false);
        } else {
#ifdef __EMSCRIPTEN__
            ImGui::TextWrapped("Select a machine whose firmware is bundled, or restore "
                               "a supported session. ROM downloads are unavailable in the browser.");
#else
            const bool busy = romStatusPanel && romStatusPanel->downloadRunning();
            ImGui::TextWrapped("Download the ROMs: the machine then starts by itself. "
                               "Or drop your ROM file onto this window.");
            ImGui::BeginDisabled(busy);
            if (ImGui::Button("Download missing ROMs")) openRomSetup(true);
            if (ImGui::Button("Reload ROM")) reloadMissingFirmware();
            ImGui::EndDisabled();
            if (busy) ImGui::TextWrapped("Downloading ROMs. Progress and Cancel are in ROM Status.");
#endif
            if (ImGui::Button("ROM status / details")) openRomSetup(false);
        }
        ImGui::Spacing();
        ImGui::TextWrapped("%s", romStatus.c_str());
    }
    ImGui::EndChild();
}
