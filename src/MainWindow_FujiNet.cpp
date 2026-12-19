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
#include "EmulationController.h"
#include "DevicePanelCoordinator.h"
#include "FujiNetCard.h"
#include "FujiNetCardFactory.h"
#include "FujiNet_ImGui.h"
#include "Logger.h"
#include "NetworkCoordinator.h"
#include "PrinterCoordinator.h"
#include "SerialPort.h"
#include "Settings.h"
#include "SlotProvisioningCoordinator.h"
#include "SpTransport.h"
#include "SystemProfile.h"
#include "imgui.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

bool MainWindow::plugFujiNetFromCli(int& slot, bool slotExplicit, bool serial,
                                    const std::string& serialDevice,
                                    int tcpPort, std::string& errOut)
{
    if (slot < 1 || slot > 7) { errOut = "slot must be 1-7"; return false; }
    if (pom2::profileConfig(activeProfile).noPhysicalSlots) {
        errOut = "the active //c-class profile has no physical expansion slots";
        return false;
    }

    {
        auto st = controller->lockState();
        auto& bus = st.memory().slotBus();

        if (bus.peripheral(slot) != nullptr && !slotExplicit) {
            // The user never named a slot — 7 is only POM2's preference, and its
            // own first-run default puts a Le Chat Mauve there, so refusing here
            // would make the documented bare `--fujinet` fail on a stock install.
            // Fall back the way docs/fujinet_plan.md specifies. Downwards from 7:
            // [C] II Plus monitor $FABA decrements the slot page before each probe:
            // the autostart scan walks slots high to low, so the highest free slot
            // is the one most likely to be reached before the Disk II in 6.
            // Never slot 3 on a //e: $C300 is the motherboard's there.
            const int free = std::max(0, pom2::findFreeSlot(bus, 0, pom2::profileConfig(activeProfile).iieMode));
            if (free == 0) {
                errOut = "no free slot the machine can start from: free one, for "
                         "instance --slot 7=empty --fujinet";
                return false;
            }
            pom2::log().info("CLI", "--fujinet: slot " + std::to_string(slot) +
                                        " holds " +
                                        std::string(bus.peripheral(slot)->name()) +
                                        ", using free slot " + std::to_string(free));
            slot = free;
        }

        if (bus.peripheral(slot) != nullptr) {
            errOut = "slot " + std::to_string(slot) + " already holds " +
                     std::string(bus.peripheral(slot)->name()) +
                     " — pick a free slot with --fujinet-slot";
            return false;
        }

        plugDeferredFujiNet(st, slot, serial, serialDevice, tcpPort);
    }

    if (!startDeferredFujiNetLinks(&errOut)) {
        // The CLI reports a transport it could not open as a failure, and did
        // so before the card existed. Undo the plug so the two answers agree.
        //
        // Two-phase, like every other card teardown: take the card off the
        // bus under the lock, let it die once the lock is gone. The drain
        // above starts EVERY queued link, so a sibling whose link came up
        // is live here and `~FujiNetCard` joins its worker — under
        // stateMutex that is the freeze `SlotRebuildCoordinator::
        // stopHostWorkers` exists to prevent.
        std::unique_ptr<SlotPeripheral> dead;
        {
            auto st = controller->lockState();
            dead = st.memory().slotBus().unplug(slot);
        }
        dead.reset();
        return false;
    }

    // Remember it so every later slot rebuild reproduces it — see the header.
    rememberCliFujiNet(slot, slotExplicit, serial, serialDevice, tcpPort);
    return true;
}

void MainWindow::rememberCliFujiNet(int slot, bool slotExplicit, bool serial,
                                    const std::string& serialDevice, int tcpPort)
{
    cliFujiNetSlot_         = slot;
    cliFujiNetSlotExplicit_ = slotExplicit;
    cliFujiNetSerial_       = serial;
    cliFujiNetSerialPath_   = serialDevice;
    cliFujiNetPort_         = tcpPort;
}

void MainWindow::plugDeferredFujiNet(const pom2::StateAccess& st, int slot, bool serial,
                                     const std::string& serialDevice, int tcpPort)
{
    auto card = pom2::makeFujiNetCard(
        slot, settings->getBool("uthernet_allow_loopback", false));
    card->setMemory(&st.memory());
    card->setCpu(&st.cpu());
    auto& link = card->transportLink();
    if (serial)
        link.setSerialMode(serialDevice, pom2::SerialPort::kDefaultBaud);
    else
        link.setTcpMode(static_cast<uint16_t>(tcpPort));

    st.memory().slotBus().plug(slot, std::move(card));
    pendingFujiNetSlots_.push_back(slot);
}

bool MainWindow::startDeferredFujiNetLinks(std::string* errOut)
{
    if (pendingFujiNetSlots_.empty()) return true;
    std::vector<int> slots;
    slots.swap(pendingFujiNetSlots_);
    bool allStarted = true;
    for (int slot : slots) {
        // Topology read: every writer of the SlotBus is this thread, and the
        // CPU worker is stopped across every rebuild that queues one of
        // these, so the pointer stays valid for the start() below — which is
        // the whole point of doing it out here.
        auto* card = dynamic_cast<pom2::FujiNetCard*>(
            controller->memory().slotBus().peripheral(slot));
        if (!card) continue;
        std::string err;
        if (card->transportLink().start(err)) continue;
        allStarted = false;
        if (errOut && errOut->empty()) *errOut = err;
        pom2::log().warn("FujiNet", "link not started: " + err);
    }
    return allStarted;
}

void MainWindow::renderFujiNetPanelWindow()
{
    if (!show(pom2::PanelId::FujiNet)) return;

    // One acquisition for the snapshot, one for whatever the frame asked for.
    // What this replaces bound `auto& link = card->transportLink()` OUTSIDE
    // any lock and then wrote through that reference inside SIX separate
    // critical sections — a slot rebuild between any two of them left the rest
    // writing to a freed link — and applied the timeout change with no lock at
    // all.
    auto snap = networkCoordinator_->captureFujiNetPanel(*controller);
    snap.topologyGeneration = mediaPanelSeedGen_;

    // Both of these take the machine lock themselves, so they must stay
    // outside any guard: stateMutex is non-recursive.
    //
    // Outranked iff the arbitration picked something OTHER than this tap.
    snap.printerOutranked =
        snap.printerTap &&
        printerCoordinator_->captureHost(*controller).source !=
            pom2::PrinterCoordinator::SourceKind::FujiNet;
    snap.hostClockCard =
        devicePanelCoordinator_->captureInventory().clockPlugged();

    const auto r = fujiNetPanel->render("FujiNet", show(pom2::PanelId::FujiNet), snap);
    if (!snap.plugged) return;

    // The web-UI button has no portable "open a URL" helper in POM2, so the
    // coordinator surfaces the address on the status line instead.
    auto command = r;
    if (r.requestBootConfig) {
        pendingFujiNetBootSlot_ = snap.slot;
        pendingFujiNetBootGeneration_ = snap.topologyGeneration;
        pendingFujiNetBootUntil_ = lastFrameTime + 15.0;
        if (!snap.connected) {
            if (snap.transport == pom2::FujiNet_ImGui::Transport::Off &&
                !command.transportChanged) {
                command.transportChanged = true;
                command.transportTo = pom2::FujiNet_ImGui::Transport::Tcp;
            }
            if (!snap.running) command.requestStart = true;
            if ((command.transportChanged
                    ? command.transportTo == pom2::FujiNet_ImGui::Transport::Tcp
                    : snap.transport == pom2::FujiNet_ImGui::Transport::Tcp) &&
                !snap.helperRunning)
                command.requestHelperStart = true;
            tapeStatusMessage = "Waiting for FujiNet to connect...";
            tapeStatusUntil = lastFrameTime + 15.0;
        }
    }
    networkCoordinator_->applyFujiNetPanel(*controller, command);
}

void MainWindow::servicePendingFujiNetBoot()
{
    if (!pendingFujiNetBootSlot_) return;

    const auto snap = networkCoordinator_->captureFujiNetPanel(*controller);
    if (!snap.plugged || snap.slot != pendingFujiNetBootSlot_ ||
        mediaPanelSeedGen_ != pendingFujiNetBootGeneration_) {
        tapeStatusMessage = "FujiNet boot cancelled: slot configuration changed.";
    } else if (snap.connected) {
        const bool booted = controller->bootFromSlot(snap.slot);
        tapeStatusMessage = booted
            ? "Booting FujiNet drive 1 (CONFIG when enabled)."
            : "Could not boot FujiNet slot " + std::to_string(snap.slot);
    } else if (lastFrameTime >= pendingFujiNetBootUntil_) {
        tapeStatusMessage = "FujiNet did not connect. Check the link and program.";
    } else {
        return;
    }
    pendingFujiNetBootSlot_ = 0;
    tapeStatusUntil = lastFrameTime + 6.0;
}
