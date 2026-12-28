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

// `plugSlotsFromSettings` is the composition root for peripherals: it reads
// `slot_N_card`, honours the profile's built-in slots (which override the
// settings and grey out their row in Slot Config), and hands each card the
// runtime seam it cannot build for itself — a SuperSerial transport, the
// W5100's host socket factory and name resolver, a FujiNet link. That
// injection is the layer guard's doing: a DEVICES card reaching into RUNTIME
// to construct its own transport is exactly what the manifests forbid.
//
// It takes a `const pom2::StateAccess&` rather than taking the lock itself,
// because it is called from both locked and unlocked callers and `stateMutex`
// is NON-RECURSIVE. The handle is the caller's proof of ownership.

#include "MainWindow.h"
#include "AlsCpmCard.h"
#include "Apple2Display.h"
#include "AudioCoordinator.h"
#include "CardVideoSource.h"
#include "DiskController_ImGui.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "EzColorCard.h"
#include "FujiNetCard.h"
#include "LeChatMauveCard.h"
#include "LironCard.h"
#include "Logger.h"
#include "Memory.h"
#include "NetworkCardSettings.h"
#include "NetworkCoordinator.h"
#include "PrinterSoundDevice.h"
#include "ProDOSHardDiskCard.h"
#include "SaturnCard.h"
#include "Settings.h"
#include "SlotCardFactory.h"
#include "SlotConfigurationCoordinator.h"
#include "SlotProvisioningCoordinator.h"
#include "SmartPortCard.h"
#include "SoftCardZ80.h"
#include "SuperSerialCard.h"
#include "SuperSerialTcpTransport.h"
#include "SuperSerialTransport.h"
#include "SystemProfile.h"
#include "TranswarpCard.h"
#include "MountainMusicSystem.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

void MainWindow::plugSlotsFromSettings(const pom2::StateAccess& st)
{
    namespace fs = std::filesystem;

    // The fresh-install default map (grappler / mockingboard / — / mouseaw /
    // smartport35 / diskii / chatmauve, slot 3 deliberately empty because the
    // //e's 80 columns are internal $C300 ROM + the AUX connector, not a slot
    // card) now lives in SlotConfigurationCoordinator, next to the settings
    // lookup that falls back to it. CLAUDE.md documents the map itself.

    // The effective plan: settings defaults, the legacy `clock_card_enable`
    // opt-out, profile-forced built-in slots, the //c-class no-physical-slots
    // rule and the single-instance policy, resolved in one place.
    //
    // What it is NOT is a record of what ended up plugged. The plan holds what
    // the user asked for; a missing ROM or a session-only auto-provisioned
    // card does not rewrite it, so a CFFA whose firmware is absent today is
    // still a CFFA in the config tomorrow. The live SlotBus is the authority
    // on what is actually there, and the panel reads it separately.
    const auto& plan = slotConfigCoordinator_->resolve(*settings, activeProfile);
    for (int s = 1; s <= 7; ++s) slotCards[s] = plan[s];

    // Every card is rebuilt below, and a drive that was spinning goes with
    // its card without ever sending the motor-off its spin loop waits for:
    // the hum looped on after a profile switch or a Slot Config apply (bug
    // hunt 2026-10-16). Both mechanical-sound sources spin down (FloppySoundDevice::reset).
    controller->floppySound525().reset();
    controller->floppySound35().reset();

    // Read once for every factory Request below: the CFFA firmware comes in
    // an NMOS and a 65C02 variant and the factory picks by this.
    const bool cpuIsCmosForSlots =
        st.cpu().getCpuMode() == M6502::CpuMode::CMOS;
    // Every card is built by the factory with the configuration its settings
    // give it (SlotCardFactory::create); what stays here is wiring — the CPU
    // and Memory, audio, host transports, display seams. The session ratchet
    // (`session_catalog`) builds the same cards the same way.
    auto buildCard = [&](int slot, const std::string& kind) {
        if (kind.empty()) return;
        if (kind == "hdv") {
            const auto saved = settings->getString("hdv_path", "");
            std::error_code ec;
            if (!saved.empty() && fs::is_regular_file(pom2::fsPath(saved), ec)) hdvPath = saved;
        }

        auto made = slotCardFactory_->create(
            {kind, slot, cpuIsCmosForSlots, activeProfile, settings.get()});
        if (kind == "mouse" || kind == "mouseaw" || kind == "iicmouse")
            mouseRomStatus = made.status;
        if (!made.warning.empty())
            pom2::log().warn(made.warningCategory.c_str(), made.warning);
        if (!made) {
            if (made.warning.empty())
                pom2::log().warn("Slots", "Slot " + std::to_string(slot) +
                                 " has unknown card type '" + kind + "' — leaving empty");
            return;
        }

        // Wire the implementation actually returned by the factory. A ROM
        // fallback can yield a different device from the requested one.
        auto* card = made.card.get();
        auto* serial = dynamic_cast<SuperSerialCard*>(card);
        auto* fuji = dynamic_cast<pom2::FujiNetCard*>(card);
        auto* rgb = dynamic_cast<LeChatMauveCard*>(card);
        if (auto* disk = dynamic_cast<DiskIICard*>(card)) {
            disk->setCpu(&st.cpu());
            disk->setFloppySound(&controller->floppySound525());
            if (slot == 6) disk->setIWM(&controller->iwm());
            diskPanels.push_back(std::make_unique<pom2::DiskController_ImGui>());
            if (!diskPanel) diskPanel = diskPanels.front().get();
        } else if (auto* smart = dynamic_cast<pom2::SmartPortCard*>(card)) {
            smart->setFloppySound(&controller->floppySound35());
        } else if (auto* liron = dynamic_cast<pom2::LironCard*>(card)) {
            liron->setFloppySound(&controller->floppySound35());
        } else if (rgb) {
            rgb->setMemory(&st.memory());
        } else if (auto* ez = dynamic_cast<EzColorCard*>(card)) {
            ez->setCpu(&st.cpu());
        } else if (auto* z80 = dynamic_cast<SoftCardZ80*>(card)) {
            z80->setMemory(&st.memory());
            z80->setCpu(&st.cpu());
        } else if (auto* als = dynamic_cast<AlsCpmCard*>(card)) {
            als->setMemory(&st.memory());
            als->setCpu(&st.cpu());
        } else if (auto* saturn = dynamic_cast<SaturnCard*>(card)) {
            saturn->setMemory(&st.memory());
        } else if (auto* transwarp = dynamic_cast<pom2::TranswarpCard*>(card)) {
            transwarp->setMemory(&st.memory());
        } else if (auto* music1 = dynamic_cast<pom2::MusicSystemCard1*>(card)) {
            music1->setMemory(&st.memory());
        } else if (auto* music2 = dynamic_cast<pom2::MusicSystemCard2*>(card)) {
            music2->setMemory(&st.memory());
        } else if (auto* ethernet = dynamic_cast<pom2::UthernetCard*>(card)) {
            pom2::configureUthernet(*ethernet, *settings);
        } else if (auto* ethernetII = dynamic_cast<pom2::UthernetIICard*>(card)) {
            pom2::configureUthernetII(*ethernetII, *settings);
        } else if (fuji) {
            fuji->setMemory(&st.memory());
            fuji->setCpu(&st.cpu());
            if (pom2::configureFujiNet(*fuji, *settings, slot))
                pendingFujiNetSlots_.push_back(slot);
        } else if (serial) {
            if (!made.resourcePath.empty())
                pom2::log().info("SSC", "slot " + std::to_string(slot) +
                                 ": Apple firmware " + made.resourcePath);
            // Preserve terminal control bytes and CR/LF state across calls.
            serial->setKeyboardSink([&mem = st.memory()](uint8_t b) {
                const char buf[1] = {static_cast<char>(b)};
                mem.pasteKeyStream(buf, 1);
            });
        }

        audioCoordinator_->configureMixerCard(*card, slot, *settings, &st.cpu());
        if (auto* source = card->audioSource()) registerAudioSource(source);

        // SlotBus owns the card from here. The primary SSC lookup and the
        // display both need a live slot. Open links only after unlocking.
        st.memory().slotBus().plug(slot, std::move(made.card));
        if (rgb) display->setChatMauveCard(rgb);
        if (auto* video = dynamic_cast<pom2::CardVideoSource*>(card))
            plugCardVideoSource(video, slot, kind.c_str());
        if (fuji) {
            const std::string suffix = "_slot" + std::to_string(slot);
            networkCoordinator_->setHelperPath(
                settings->getString("fujinet_helper_path" + suffix, ""));
        }
        if (serial) {
            const std::string suffix = "_slot" + std::to_string(slot);
            const bool primary = serial == primarySerialCard();
            serial->setRawMode(settings->getBool("ssc_raw_mode" + suffix,
                                                primary && settings->getBool("ssc_raw_mode", false)));
            serial->setTransport(pom2::makeSuperSerialTcpTransport(*serial, slot));
            serial->setPort(pom2::superSerialPort(*settings, slot, primary));
            if (const auto port = pom2::superSerialListener(*settings, slot, primary))
                pendingSscListeners_.push_back({slot, *port});
        }
    };

    auto runtimeOverlays = [&] {
        // The printer's mechanical sound is not owned by any card, but it IS
        // swept away with the card-owned ones: both rebuild paths call
        // unregisterAllAudioSources() before getting here. Re-registering it on
        // every rebuild is what keeps it alive across a profile switch and a Slot
        // Config "Apply" — registerAudioSource() is idempotent, so the
        // constructor's first pass through here simply arms it.
        registerAudioSource(printerSound.get());

        // Re-apply a `--fujinet` card requested on the command line.
        //
        // It is deliberately not in the settings file (a one-shot CLI card must
        // not leak into the user's saved slot config), so the re-seed at the top
        // of this function has just erased it. Doing it here means applyProfile's
        // step 7 reproduces the card, which matters twice: `--preset` no longer
        // destroys it moments after the CLI logged success, and because step 7
        // runs BEFORE step 11's cold boot, the autostart scan still finds a
        // FujiNet on its first pass.
        if (cliFujiNetSlot_ > 0 &&
            !pom2::profileConfig(activeProfile).noPhysicalSlots) {
            int s = cliFujiNetSlot_;
            auto& bus = st.memory().slotBus();
            if (bus.peripheral(s) != nullptr && !cliFujiNetSlotExplicit_) {
                // Same relocation plugFujiNetFromCli does on the live bus:
                // slot 7 is POM2's preference and the fresh-install Chat Mauve
                // lives there, so a remembered `--fujinet` without --fujinet-slot
                // must not die with "slot is taken after the rebuild".
                const int free = std::max(0, pom2::findFreeSlot(
                    bus, 0, pom2::profileConfig(activeProfile).iieMode));
                if (free != 0) {
                    pom2::log().info("CLI", "--fujinet: slot " +
                                                std::to_string(s) +
                                                " holds " +
                                                std::string(bus.peripheral(s)->name()) +
                                                ", using free slot " +
                                                std::to_string(free));
                    s = free;
                    cliFujiNetSlot_ = free;
                }
            }
            if (bus.peripheral(s) != nullptr && cliSlotOverridesPending_) {
                // Not final: a `--slot N=KEY` still to come may free it (the
                // `--slot 7=empty --fujinet-slot 7` case, whose preset rebuild
                // still has the Chat Mauve in 7). main.cpp says whether the
                // card was plugged once the overrides are done.
                pom2::log().info("CLI", "--fujinet: slot " + std::to_string(s) +
                                            " holds " +
                                            std::string(bus.peripheral(s)->name()) +
                                            " until the --slot overrides run");
            } else if (bus.peripheral(s) != nullptr) {
                pom2::log().warn("CLI", "--fujinet: slot " + std::to_string(s) +
                                            " is taken after the rebuild — card "
                                            "not restored");
            } else {
                plugDeferredFujiNet(st, s, cliFujiNetSerial_, cliFujiNetSerialPath_,
                                    cliFujiNetPort_);
            }
        }
    };

    const auto restored = slotConfigCoordinator_->buildResolvedPlan(
        st, *settings, activeProfile,
        [&] { return pom2::SlotConfigurationCoordinator::BuildClocks{
            controller->emulatedCpuClockHz(), controller->machineCpuClockHz(),
            static_cast<double>(pom2VideoTiming(controller->getVideoStandard()).cpuClockHz) }; },
        buildCard, runtimeOverlays);
    for (const std::string& warning : restored.warnings)
        pom2::log().warn("Storage", warning);
    for (const std::string& key : restored.unresolvedPathKeys)
        settings->holdUnresolvedPath(key);

    // The HDV panel's status line is derived, not remembered.
    if (auto* hdv = primaryHdvCard()) {
        hdvStatus = hdv->isImageLoaded()
                        ? std::string("loaded: ") + hdv->getImagePath()
                        : "no image mounted";
        hdvPath = hdv->isImageLoaded() ? hdv->getImagePath() : std::string();
    } else {
        hdvStatus = "no image mounted";
    }
}
