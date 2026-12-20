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
#include "ProfileSwitch.h"
#include "AudioCoordinator.h"
#include "SlotRestart.h"
#include "SlotRebuildCoordinator.h"
#include "StorageCoordinator.h"
#include "DevicePanelCoordinator.h"
#include "PrinterCoordinator.h"
#include "AiControlServer.h"
#include "Apple2Display.h"
#include "Version.h"
#include "CharRomCatalog.h"
#include "EmulationController.h"
#include "Logger.h"
#include "Memory.h"
#include "ProfileBurstBoard.h"
#include "Settings.h"
#include "SlotBus.h"
#include "FujiNetCard.h"
#include "SuperSerialCard.h"
#include "SystemProfile.h"

#include <GLFW/glfw3.h>
#include <exception>
#include <vector>

// ─── Emulation restart ──────────────────────────────────────────────────

M6502::CpuMode MainWindow::resolveCpuMode(M6502::CpuMode profileDefault) const
{
    return pom2::resolveCpuModeSetting(*settings, profileDefault);   // ProfileSwitch.h
}

float MainWindow::floppyMotorPitchForProfile(pom2::SystemProfile p)
{
    switch (p) {
        case pom2::SystemProfile::AppleIIc:
        case pom2::SystemProfile::AppleIIcPlus:
        case pom2::SystemProfile::AppleIIcPAL:
            return 1.4f;       // [F] ear setting — see MainWindow.h
        default:
            return 1.0f;       // original Disk II Shugart — native rate
    }
}

void MainWindow::stopSlotNetworkWorkers()
{
    // Same shape as NetworkCoordinator's Stop button: resolve the cards
    // under a brief lock, join their workers once it is gone. The CPU
    // worker is already stopped on every caller; the AI server is still
    // attached until beginLocked, so this must not run while holding
    // stateMutex (the mutex is non-recursive and the join can take
    // seconds).
    //
    // Never throws: the callers (`applyProfile`, `restartEmulationFromSettings`)
    // have already committed the profile and stopped the worker, and main()
    // has no catch — an escaping exception is a `std::terminate` with no log
    // line. Each card's stop is tried even if a sibling's threw.
    //
    // The ADTPro server on an Ethernet card or on the cassette jacks first
    // (MainWindow_AdtPro.cpp; never throws): it holds files, and the machine
    // about to be replaced points at it.
    stopAdtMachineLinks();
    std::vector<pom2::FujiNetTransport*> links;
    std::vector<SuperSerialCard*> serials;
    try {
        links.reserve(SlotBus::kSlotCount);
        serials.reserve(SlotBus::kSlotCount);
        auto st = controller->lockState();
        auto& bus = st.memory().slotBus();
        for (int slot = 0; slot < SlotBus::kSlotCount; ++slot) {
            if (auto* fn = dynamic_cast<pom2::FujiNetCard*>(bus.peripheral(slot)))
                links.push_back(&fn->transportLink());
            if (auto* ssc = dynamic_cast<SuperSerialCard*>(bus.peripheral(slot)))
                serials.push_back(ssc);
        }
    } catch (...) {
        pom2::log().warn("Slots", "host worker sweep failed; "
                         "destructors will join under the lock");
        return;
    }
    for (auto* link : links) {
        try {
            link->stop();
        } catch (const std::exception& e) {
            pom2::log().warn("Slots",
                std::string("FujiNet worker stop failed: ") + e.what());
        } catch (...) {
            pom2::log().warn("Slots", "FujiNet worker stop failed");
        }
    }
    for (auto* ssc : serials) {
        try {
            ssc->stopListening();
        } catch (const std::exception& e) {
            pom2::log().warn("Slots",
                std::string("SSC listener stop failed: ") + e.what());
        } catch (...) {
            pom2::log().warn("Slots", "SSC listener stop failed");
        }
    }
}

void MainWindow::abandonSlotRebuild(const char* what, const std::string& why)
{
    try {
        auto st = controller->lockState();
        slotRebuildCoordinator_->abandonLocked(st);
    } catch (const std::exception& e) {
        pom2::log().warn("Slots", std::string("abandoning the rebuild "
                         "failed too: ") + e.what());
    } catch (...) {
        pom2::log().warn("Slots", "abandoning the rebuild failed too");
    }
    tapeStatusMessage = std::string(what) + " failed: " + why +
                        " — machine paused; apply again once fixed";
    tapeStatusUntil = lastFrameTime + 12.0;
    pom2::log().warn("Slots", tapeStatusMessage);
}

void MainWindow::applyProfile(pom2::SystemProfile p)
{
    try {
        applyProfileTransaction(p);
        // A profile switch is a cold start of another machine, rebuilt
        // under the lock: the speaker's lead runs wide again for a few
        // seconds (AudioWarmup.h).
        if (audioCoordinator_) audioCoordinator_->beginWarmup();
    } catch (const std::exception& e) {
        abandonSlotRebuild("Profile switch", e.what());
    } catch (...) {
        abandonSlotRebuild("Profile switch", "unknown error");
    }
}

bool MainWindow::restartEmulationFromSettings()
{
    try {
        return restartEmulationTransaction();
    } catch (const std::exception& e) {
        abandonSlotRebuild("Slot rebuild", e.what());
    } catch (...) {
        abandonSlotRebuild("Slot rebuild", "unknown error");
    }
    return false;
}

void MainWindow::applyProfileTransaction(pom2::SystemProfile p)
{
    // The machine half lives in ProfileSwitch.cpp (TODO G5-6), where a test
    // can drive it; what stays here is what only the window knows. Each hook
    // runs at the point the inline code used to do the same thing — the
    // step numbers in ProfileSwitch.h are the ones these comments used.
    const auto& cfg = pom2::profileConfig(p);
    pom2::ProfileSwitchHooks hooks;
    hooks.flushMedia = [this](std::string& err) { return flushSlotMedia(err); };
    hooks.sessionMachine = sessionMachineActive_;
    if (sessionMachineActive_)
        pom2::log().info("Profile", "the session's disks stay with it: the new machine starts with yours");
    hooks.afterFlush = [this, p] {
        // Stop FujiNet / SSC host workers before the cards they talk to go.
        slotRebuildCoordinator_->prepareAfterFlush();
        slotRebuildCoordinator_->stopHostWorkers();
        // 0. Commit the active profile NOW — plugSlotsFromSettings (step 7)
        //    reads it to pick the built-in slots and the ROM identities.
        activeProfile = p;
    };
    hooks.beginLocked = [this](pom2::StateAccess& st) {
        slotRebuildCoordinator_->beginLocked(st);
    };
    // The user's pick, on a machine it fits (the toolbar's rule): a ][+'s 2 KB
    // set on a //e has no MouseText, and turned ALTCHAR text into flashing
    // capitals. The choice is kept for the machines it is for.
    const bool charRomFits = charRomLocale != pom2::CharRomLocale::ProfileDefault &&
        pom2::charRomFitsProfile(pom2::charRomEntry(charRomLocale), p);
    hooks.charRomOverride = [this, charRomFits]() -> std::string {
        return charRomFits ? pom2::resolveCharRomPath(charRomLocale) : std::string();
    };
    hooks.charRomBank = charRomFits ? pom2::charRomBank(charRomLocale) : 0;
    hooks.plugSlots = [this](pom2::StateAccess& st, bool iieMode) {
        display->setAuxMemory(iieMode ? st.memory().auxData() : nullptr);
        plugSlotsFromSettings(st);
        // New cards start their host counter at 0 while the pointer's is
        // wherever it is: seeded, or the first motion jumped the guest
        // cursor by up to 128 units.
        (void)controller->seedHostMiceLocked(controller->lastHostMouseLocked());
        // The Slot Config draft and the media panels' input fields describe
        // the machine that just left.
        slotDraftInited_ = false;
        ++mediaPanelSeedGen_;
    };
    hooks.afterPlug = [this, &cfg, p] {
        // 7a. Deferred: the link start() and the SSC bind can block.
        (void)startDeferredFujiNetLinks();
        startDeferredSscListeners();
        // The board's colour-burst gate (ColourBurst.h BurstRules): the 1977
        // ][ predates Revision 7's window. The SDK takes the same rule.
        display->setBurstBoard(pom2::burstBoardFor(p));
        // 7b. A profile that SHIPS an on-board Le Chat Mauve (the //c PAL's
        //     adapter) comes up in its RGB mode.
        bool builtinRgb = false;
        for (int s = 1; s <= 7; ++s)
            if (cfg.builtInSlots[s].has_value() &&
                cfg.builtInSlots[s]->cardKey == "chatmauve")
                builtinRgb = true;
        // ...and a profile that does NOT must give the user's pipeline back:
        // the forced RGB used to stick, and the live mode is persisted at
        // quit, so one visit to the //c PAL rewrote `hi_res_mode` for good.
        const bool rgbAdapterLive =
            devicePanelCoordinator_->captureInventory().chatMauvePlugged();
        const auto sw = Apple2Display::modeForProfileSwitch(
            display->getHiResMode(), builtinRgb && rgbAdapterLive,
            preBuiltinRgbModeSet_, preBuiltinRgbMode_);
        // Runs with the state lock released (ProfileSwitch step 7a), and the
        // AI server keeps the display across a switch: synced, so a /screen
        // capture in flight is not cleared under it.
        if (sw.mode != display->getHiResMode()) display->setHiResModeSynced(sw.mode);
        preBuiltinRgbModeSet_ = sw.hasRemembered;
        preBuiltinRgbMode_    = sw.remembered;
    };
    hooks.publishLocked = [this](pom2::StateAccess& st) {
        slotRebuildCoordinator_->publishLocked(st);
    };

    const auto r = pom2::switchProfile(*controller, *storageCoordinator_, *settings,
                                       p, !settingsReadOnly() && !restoringSavedProfile_,
                                       hooks);
    if (!r.applied) {
        tapeStatusMessage = "Profile switch refused: " + r.error;
        tapeStatusUntil = lastFrameTime + 8.0;
        pom2::log().warn("Profile", tapeStatusMessage);
        return;
    }
    sessionMachineActive_ = false;
    romStatus  = r.romStatus;
    romLoaded_ = r.romLoaded;
    if (r.romLoaded) romPath = r.romPath;
    charRomPath = r.charRomPath;
    diskSavedCyclesPerFrame = cfg.defaultCyclesPerFrame;
    // The internal //c drive is a Sony mechanism that spins up faster.
    controller->floppySound525().setMotorPitch(floppyMotorPitchForProfile(p));
    updateDriveSoundBank();

    if (window) {
        std::string title = "POM2 " POM2_VERSION_STRING " — ";
        title.append(cfg.displayName);
        glfwSetWindowTitle(window, title.c_str());
    }
    pom2::log().info("Profile",
        std::string("Active = ") + std::string(cfg.displayName) +
        ", ROM = " + (r.romPath.empty() ? "<missing>" : r.romPath) +
        ", CPU = " + (r.cpuIsCmos ? "65C02" : "NMOS"));
    aiServer->setProfileLabel(std::string(cfg.displayName));

    // Slot Configuration follows the machine: a //c or a //c Plus has no
    // slots, so its tab goes away there, and comes back on a machine that
    // has them — in the dock group it was in, which ImGui remembers.
    if (cfg.noPhysicalSlots) {
        if (show(pom2::PanelId::SlotConfig)) slotConfigHiddenByProfile_ = true;
        show(pom2::PanelId::SlotConfig) = false;
    } else if (slotConfigHiddenByProfile_) {
        show(pom2::PanelId::SlotConfig) = true;
        slotConfigHiddenByProfile_ = false;
        slotConfigQuietFrames_ = 3;      // reappear behind, not in front
    }
}

bool MainWindow::restartEmulationTransaction()
{
    // Apply may already own the staged plan. A firmware toggle instead
    // rebuilds the loaded session's cards, leaving startup slots untouched.
    const pom2::SessionSlotPlan sessionPlan(*slotConfigCoordinator_,
        sessionMachineActive_ ? &slotCards : nullptr);
    pom2::SlotRestartHooks hooks;
    hooks.flushMedia = [this](std::string& err) { return flushSlotMedia(err); };
    hooks.plugSlots = [this](pom2::StateAccess& st) {
        plugSlotsFromSettings(st);
        slotDraftInited_ = false;
        ++mediaPanelSeedGen_;
    };
    hooks.afterPlug = [this] {
        (void)startDeferredFujiNetLinks();
        startDeferredSscListeners();
    };

    std::string error;
    if (!pom2::restartSlots(*controller, *storageCoordinator_, *slotRebuildCoordinator_,
                            *settings, activeProfile, sessionMachineActive_, hooks, error)) {
        tapeStatusMessage = error;
        tapeStatusUntil = lastFrameTime + 8.0;
        pom2::log().warn("Slots", error);
        return false;
    }
    pom2::log().info("Slots", "Cold-booted with the new slot mapping (RAM wiped).");
    return true;
}
