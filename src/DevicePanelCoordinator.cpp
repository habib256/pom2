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

#include "DevicePanelCoordinator.h"

#include "EmulationController.h"
#include "ClockCard.h"
#include "FujiNetCard.h"
#include "LeChatMauveCard.h"
#include "NetworkBackend.h"
#include "OwnListenerPorts.h"
#include "GrapplerCard.h"
#include "PrinterCard.h"
#include "Logger.h"
#include "Settings.h"
#include "SlirpNetworkBackend.h"
#include "SlotBus.h"
#include "SystemProfile.h"
#include "SmartPortCard.h"
#include "SuperSerialCard.h"
#include "SuperSerialTcpTransport.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "adtpro/AdtMachineTransport.h"

#include <exception>
#include <string>

namespace pom2 {
namespace {

template <typename Card>
Card* findCard(SlotBus& bus)
{
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        if (auto* card = dynamic_cast<Card*>(bus.peripheral(slot)))
            return card;
    }
    return nullptr;
}

} // namespace

SystemProfile DevicePanelCoordinator::activeProfile() const
{
    // See the header: the persisted key is absent on every restore path, and
    // `profileFromKey("")` answers a ][+ — which reads as "has slots".
    return liveProfile_ ? liveProfile_()
                        : profileFromKey(settings_.getString("system_profile", ""));
}

DevicePanelCoordinator::DevicePanelCoordinator(EmulationController& controller,
                                               Settings& settings)
    : controller_(controller), settings_(settings)
{
}

DevicePanelCoordinator::InventorySnapshot
DevicePanelCoordinator::captureInventory() const
{
    InventorySnapshot snapshot;
    auto state = controller_.lockState();
    auto& bus = state.memory().slotBus();
    if (const auto* card = findCard<LeChatMauveCard>(bus))
        snapshot.chatMauveSlot = card->getSlot();
    if (const auto* card = findCard<SmartPortCard>(bus))
        snapshot.smartPortSlot = card->getSlot();
    if (const auto* card = findCard<FujiNetCard>(bus))
        snapshot.fujiNetSlot = card->getSlot();
    if (const auto* card = findCard<UthernetCard>(bus))
        snapshot.uthernetSlot = card->getSlot();
    if (const auto* card = findCard<UthernetIICard>(bus))
        snapshot.uthernetIISlot = card->getSlot();
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        const auto* peripheral = bus.peripheral(slot);
        if (dynamic_cast<const SuperSerialCard*>(peripheral))
            snapshot.serialSlots.push_back(slot);
        if (snapshot.printerSlot < 0) {
            if (dynamic_cast<const PrinterCard*>(peripheral))
                snapshot.printerSlot = slot;
        }
        if (snapshot.grapplerSlot < 0) {
            if (dynamic_cast<const GrapplerCard*>(peripheral)) {
                snapshot.grapplerSlot = slot;
            }
        }
        if (const auto* card = dynamic_cast<const ClockCard*>(peripheral)) {
            // Slots are visited ascending; keep overwriting to preserve the
            // former last-plugged/highest-slot alias semantics.
            snapshot.clockSlot = card->getSlot();
            snapshot.clockRomFromDump = card->romFromDump();
        }
    }
    return snapshot;
}

Uthernet_ImGui::Snapshot DevicePanelCoordinator::captureEthernet() const
{
    Uthernet_ImGui::Snapshot snapshot;
    snapshot.slirpCompiledIn = slirpAvailable();
    snapshot.backendChoice = settings_.getString("ethernet_backend", "slirp");

    auto state = controller_.lockState();
    auto& bus = state.memory().slotBus();

    if (const auto* card = findCard<UthernetCard>(bus)) {
        const Cs8900aDevice& chip = card->chip();
        const NetworkBackend* backend = card->backend();
        snapshot.u1Plugged = true;
        snapshot.u1Slot = card->getSlot();
        snapshot.u1Backend = backend ? std::string(backend->name()) : "none";
        snapshot.u1BackendValid = backend && backend->isValid();
        snapshot.u1Mac = chip.macAddress();
        snapshot.u1RxEnabled = chip.receiverEnabled();
        snapshot.u1TxEnabled = chip.transmitterEnabled();
        snapshot.u1Promiscuous = chip.promiscuous();
        snapshot.u1PacketPagePtr = chip.packetPagePointer();
        snapshot.u1Queued = chip.queuedFrames();
        snapshot.u1FramesSent = chip.framesSent();
        snapshot.u1FramesReceived = chip.framesReceived();
        snapshot.u1FramesFiltered = chip.framesFiltered();
    }

    if (const auto* card = findCard<UthernetIICard>(bus)) {
        const W5100Device& chip = card->chip();
        const NetworkBackend* backend = card->backend();
        snapshot.u2Plugged = true;
        snapshot.u2Slot = card->getSlot();
        snapshot.u2Backend = backend ? std::string(backend->name()) : "none";
        snapshot.u2BackendValid = backend && backend->isValid();
        snapshot.u2Mac = chip.macAddress();
        snapshot.u2Ip = chip.localIp();
        snapshot.u2VirtualDns = chip.virtualDnsEnabled();
        snapshot.u2BytesSent = chip.bytesSent();
        snapshot.u2BytesReceived = chip.bytesReceived();
        for (std::size_t i = 0; i < W5100Device::kSocketCount; ++i)
            snapshot.u2Sockets[i] = chip.socketInfo(i);
    }
    return snapshot;
}

void DevicePanelCoordinator::applyEthernet(
    const Uthernet_ImGui::FrameResult& command)
{
    if (!command.requestResetU1 && !command.requestResetU2 &&
        !command.requestVirtualDns) {
        return;
    }

    bool persistVirtualDns = false;
    {
        auto state = controller_.lockState();
        auto& bus = state.memory().slotBus();
        if (command.requestResetU1) {
            if (auto* card = findCard<UthernetCard>(bus)) card->onReset();
        }
        if (auto* card = findCard<UthernetIICard>(bus)) {
            if (command.requestResetU2) card->onReset();
            if (command.requestVirtualDns) {
                card->chip().setVirtualDnsEnabled(command.virtualDnsTo);
                persistVirtualDns = true;
            }
        }
    }
    // Settings can eventually perform host I/O. Never keep the machine lock
    // while crossing that runtime boundary.
    if (persistVirtualDns)
        settings_.setBool("uthernet2_virtual_dns", command.virtualDnsTo);
}

LeChatMauve_ImGui::Snapshot
DevicePanelCoordinator::captureChatMauve() const
{
    LeChatMauve_ImGui::Snapshot snapshot;
    auto state = controller_.lockState();
    auto& bus = state.memory().slotBus();
    if (const auto* card = findCard<LeChatMauveCard>(bus)) {
        snapshot.plugged = true;
        snapshot.slot = card->getSlot();
        snapshot.mode = card->currentMode();
        snapshot.fifoBits = card->fifoBits();
        snapshot.eightyCol = card->eightyCol();
        snapshot.an3High = card->an3High();
        snapshot.invertBit7 = card->invertBit7();
        snapshot.video7TextColour = card->video7TextColour();
        snapshot.variant = card->variant();
        snapshot.dhgrMode = card->dhgrMode();
        snapshot.eveSwitches = card->eveSwitches();
        snapshot.cpreg = card->cpreg();
        snapshot.rvb = card->rvbGraph();
        snapshot.auxShadowText = state.memory().auxShadowText();
        snapshot.auxShadowHgr = state.memory().auxShadowHgr();
    }
    return snapshot;
}

void DevicePanelCoordinator::applyChatMauve(
    const LeChatMauve_ImGui::FrameResult& command)
{
    if (!command.requestOverride && !command.requestReset &&
        !command.requestInvertBit7 && !command.requestVariant &&
        !command.requestEveSwitch && !command.requestVideo7Text) {
        return;
    }

    bool persistInvert = false;
    bool persistVideo7Text = false;
    bool persistVariant = false;
    {
        auto state = controller_.lockState();
        auto& bus = state.memory().slotBus();
        auto* card = findCard<LeChatMauveCard>(bus);
        if (!card) return;

        // Latch, model and Eve switch are machine state (the CM v5 record and
        // the replay witness): a change from the panel ends a recording and
        // closes the way back, as any change by hand does (bug hunt
        // 2026-12-17). Video-7 text and invert-bit-7 are settings.
        bool changedByHand = false;
        if (command.requestOverride) {
            card->overrideMode(command.overrideTo);
            changedByHand = true;
        }
        // The panel's "power-on state": Ctrl-Reset no longer re-arms the latch.
        if (command.requestReset) {
            card->armPowerOnLatch();
            changedByHand = true;
        }
        if (command.requestVideo7Text) {
            card->setVideo7TextColour(command.video7TextTo);
            persistVideo7Text = true;
        }
        if (command.requestInvertBit7) {
            card->setInvertBit7(command.invertBit7To);
            persistInvert = true;
        }
        if (command.requestVariant) {
            // The panel greys the RVB Graph outside slot 7; a request that
            // gets here anyway is refused, and NOT persisted — the saved
            // model would come back as a fallback on every plug.
            if (LeChatMauveCard::variantFitsSlot(command.variantTo, card->getSlot())) {
                card->setVariant(command.variantTo);   // re-arms the latch, clears the Eve switches
                persistVariant = true;
                changedByHand = true;
            } else {
                log().warn("Chat Mauve",
                    std::string("the ") + LeChatMauveCard::variantLabel(command.variantTo) +
                    " works in slot " + std::to_string(LeChatMauveCard::kRvbGraphSlot) +
                    " only; this card is in slot " + std::to_string(card->getSlot()));
            }
        }
        // A guest register poked from the UI: same path as `STA $C0Bx`.
        if (command.requestEveSwitch) {
            card->setEveSwitch(command.eveSwitch, command.eveSwitchTo);
            changedByHand = true;
        }
        if (changedByHand) controller_.noteChangedByHand();
    }

    if (persistInvert)
        settings_.setBool("chatmauve_invert_bit7", command.invertBit7To);
    if (persistVideo7Text)
        settings_.setString("chatmauve_video7_text",
                            LeChatMauveCard::video7TextColourKey(command.video7TextTo));
    if (persistVariant) {
        // A //c-class DB-15 is the Adaptateur IIc: the model is hardware
        // (`plugChatMauve` forces IIcAdapter and ignores this key). Writing
        // it here made the panel's combo look applied, then a later //e
        // session inherited the //c experiment (hunt #21).
        if (!pom2::profileConfig(activeProfile()).noPhysicalSlots)
            settings_.setString("chatmauve_variant",
                                LeChatMauveCard::variantKey(command.variantTo));
    }
}

std::vector<DevicePanelCoordinator::SerialSnapshot>
DevicePanelCoordinator::captureSerialCards() const
{
    std::vector<SerialSnapshot> snapshots;
    auto state = controller_.lockState();
    auto& bus = state.memory().slotBus();
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        const auto* card = dynamic_cast<const SuperSerialCard*>(bus.peripheral(slot));
        if (!card) continue;
        SerialSnapshot snapshot;
        snapshot.slot = slot;
        snapshot.port = card->getPort();
        snapshot.listening = card->isListening();
        snapshot.listenWanted = card->listenWanted();
        snapshot.connected = card->clientConnected();
        snapshot.rawMode = card->rawMode();
        snapshot.hayes = card->hayesActive();
        snapshot.hayesHost = card->hayesHost();
        snapshot.vsDriveActive = card->vsDriveActive();
        for (int drive = 0; drive < 2; ++drive) {
            snapshot.vsDrivePaths[drive] = card->vsDrivePath(drive);
            snapshot.vsDriveReadOnly[drive] = card->vsDriveReadOnly(drive);
        }
        snapshot.adtFolder = card->adtFolder();
        snapshot.printerTap = card->printerTap();
        snapshot.mode = static_cast<std::uint8_t>(card->mode());
        snapshot.dsw1 = card->dipSwitch1();
        snapshot.dsw2 = card->dipSwitch2();
        snapshot.cable = static_cast<std::uint8_t>(card->cable());
        snapshot.builtInPort = card->builtInPort();
        snapshot.firmwareLoaded = card->firmwareLoaded();
        snapshot.diagnostics = card->captureSerialDiagnostics();
        snapshots.push_back(std::move(snapshot));
    }
    return snapshots;
}

DevicePanelCoordinator::SerialCommandResult
DevicePanelCoordinator::applySerial(const SerialCommand& command)
{
    SerialCommandResult result;
    if (command.empty() || command.slot < 1 || command.slot >= SlotBus::kSlotCount)
        return result;

    SuperSerialCard* card = nullptr;
    {
        auto state = controller_.lockState();
        auto& bus = state.memory().slotBus();
        card = dynamic_cast<SuperSerialCard*>(bus.peripheral(command.slot));
        if (!card) return result;
        result.cardFound = true;
        if (command.requestRawMode) card->setRawMode(command.rawMode);
        if (command.requestMode && !card->builtInPort()) {
            const auto mode = static_cast<SuperSerialCard::Mode>(command.mode & 0x03);
            card->setMode(mode);
            card->setPrinterTap(mode == SuperSerialCard::Mode::Printer);
        }
        if (command.requestPrinterTap) card->setPrinterTap(command.printerTap);
        if (command.requestCable &&
            command.cable <= static_cast<std::uint8_t>(SuperSerialCard::Cable::NullModem))
            card->setCable(static_cast<SuperSerialCard::Cable>(command.cable));
    }

    // stop()/start() join a worker and bind a socket. Under stateMutex that
    // is the freeze CLAUDE.md forbids — NetworkCoordinator already moved
    // the FujiNet equivalent off this lock; Apply now does too. SlotBus
    // topology is UI-thread-confined, so the pointer stays valid across
    // the join.
    //
    // No `callMtx_` equivalent is needed here, unlike SpOverSlipLink: the
    // CPU thread never reaches `transport_` or `port` — it touches the card
    // only through the bufferMtx-guarded rings and the `listening` /
    // `connected` atomics, and the worker→card hooks take the same lock.
    // `transport_` is written by startListening / stopListening /
    // setTransport alone, all UI-thread. A card that DOES hand the CPU
    // thread a pointer into its transport (FujiNet's transact()) must not
    // copy this shape without that mutex.
    if (command.requestStopVsDrive && card->vsDriveActive()) {
        card->stopListening();
        card->setTransport(makeSuperSerialTcpTransport(*card, command.slot));
        card->setModemLinesTied(false);
        card->setRawMode(false);
        settings_.setBool("vsdrive_enabled_slot" + std::to_string(command.slot), false);
    }
    if (command.requestStartVsDrive) {
        result.startAttempted = true;
        AdtEngine::Config config;
        config.folder = command.adtFolder;
        config.volumes = command.vsDrivePaths;
        config.readOnly = command.vsDriveReadOnly;
        config.bootstrap = command.adtBootstrap;
        auto transport = makeAdtTransport(*card, config, result.error);
        if (!transport) return result;
        card->stopListening();
        card->setTransport(std::move(transport));
        {
            auto state = controller_.lockState();
            card->setRawMode(true);
            card->setModemLinesTied(true);
            card->setPrinterTap(false);
            card->setCable(SuperSerialCard::Cable::NullModem);
            if (!card->builtInPort())
                card->setMode(SuperSerialCard::Mode::Communications);
        }
        result.startSucceeded = card->startListening(0);
        if (!result.startSucceeded) result.error = "Could not start the ADTPro server.";
        if (result.startSucceeded) {
            const std::string suffix = "_slot" + std::to_string(command.slot);
            settings_.setBool("vsdrive_enabled" + suffix, true);
            for (int drive = 0; drive < 2; ++drive)
                settings_.setString("vsdrive_path" + std::to_string(drive + 1) + suffix,
                                    command.vsDrivePaths[drive]);
            for (int drive = 0; drive < 2; ++drive)
                settings_.setBool("vsdrive_read_only" + std::to_string(drive + 1) + suffix,
                                  card->vsDriveReadOnly(drive));
        }
        return result;
    }
    if (command.requestStop) {
        try {
            const bool modem = card->hayesActive();
            card->stopListening();
            if (modem) card->setTransport(makeSuperSerialTcpTransport(*card, command.slot));
        } catch (const std::exception& e) {
            log().warn("SSC", std::string("listener stop failed: ") + e.what());
        }
    }
    if (command.requestStart) {
        result.startAttempted = true;
        try {
            if (command.hayes) {
                // The guest dials: POM2's own listeners stay fenced, as for
                // the Uthernet II (SuperSerialTcpTransport.h).
                HayesDialFence fence;
                fence.ownPorts = ownListenerPorts(settings_);
                fence.allowLoopback = settings_.getBool("uthernet_allow_loopback", false);
                card->setTransport(makeSuperSerialTcpTransport(*card, command.slot, true,
                                                               command.hayesHost, std::move(fence)));
                auto state = controller_.lockState();
                card->setCable(SuperSerialCard::Cable::Modem);
                card->setPrinterTap(false);
            }
            result.startSucceeded = card->startListening(command.port);
            if (command.hayes && !result.startSucceeded)
                card->setTransport(makeSuperSerialTcpTransport(*card, command.slot));
        } catch (const std::exception& e) {
            log().warn("SSC", std::string("listener start failed: ") + e.what());
            result.startSucceeded = false;
        }
    }
    return result;
}

void DevicePanelCoordinator::persistSerial()
{
    const auto cards = captureSerialCards();
    for (const auto& card : cards) {
        const std::string suffix = "_slot" + std::to_string(card.slot);
        settings_.setBool("ssc_listening" + suffix, card.listenWanted && !card.hayes);
        // A modem's port is the BBS it dials, not the listener's (SessionSettings.cpp).
        if (!card.hayes) settings_.setInt("ssc_port" + suffix, card.port);
        settings_.setBool("ssc_raw_mode" + suffix, card.rawMode);
        settings_.setBool("ssc_printer_tap" + suffix, card.printerTap);
        settings_.setString("ssc_cable" + suffix,
            SuperSerialCard::cableKey(
                static_cast<SuperSerialCard::Cable>(card.cable)));
        if (!card.builtInPort) {
            settings_.setInt("ssc_dsw1" + suffix, card.dsw1);
            settings_.setInt("ssc_dsw2" + suffix, card.dsw2);
        }
    }
    if (!cards.empty()) {
        const auto& primary = cards.front();
        settings_.setBool("ssc_listening", primary.listenWanted && !primary.hayes);
        if (!primary.hayes) settings_.setInt("ssc_port", primary.port);
        settings_.setBool("ssc_raw_mode", primary.rawMode);
    }
}

bool DevicePanelCoordinator::setChatMauveInvertBit7(bool enabled)
{
    bool applied = false;
    {
        auto state = controller_.lockState();
        auto& bus = state.memory().slotBus();
        if (auto* card = findCard<LeChatMauveCard>(bus)) {
            card->setInvertBit7(enabled);
            applied = true;
        }
    }
    if (applied) settings_.setBool("chatmauve_invert_bit7", enabled);
    return applied;
}

} // namespace pom2
