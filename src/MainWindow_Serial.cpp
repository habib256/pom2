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
#include "Logger.h"
#include "SerialPanelState.h"
#include "Settings.h"
#include "SuperSerialCard.h"
#include "adtpro/AdtBootstrap.h"
#include "adtpro/AdtMachineTransport.h"
#include "adtpro/AdtProServer_ImGui.h"
#include "imgui.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

void MainWindow::renderSscPanelWindow()
{
    if (!show(pom2::PanelId::Ssc)) return;

    ImGui::SetNextWindowSize(ImVec2(480, 320), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Super Serial###sscPanel", &show(pom2::PanelId::Ssc))) {
        ImGui::End();
        return;
    }

    // One panel hosts every plugged SSC under a tab bar. //c boots with
    // two (printer + modem); other profiles typically run zero or one.
    // Renders ONE tab from an immutable snapshot and returns what the user
    // asked for. It touches no card: the panel used to read eight fields and
    // perform four mutations straight through a card pointer, unlocked, from
    // a tab body that a slot rebuild could invalidate mid-frame.
    using Serial = pom2::DevicePanelCoordinator::SerialSnapshot;
    using SerialCmd = pom2::DevicePanelCoordinator::SerialCommand;
    auto renderOne = [&](const Serial& ssc) -> SerialCmd {
        SerialCmd cmd;
        const int slot = ssc.slot;
        cmd.slot = slot;
        auto& tab = serialPanel_->tab(mediaPanelSeedGen_, slot, ssc.port);
        int& portDraft = tab.portDraft;
        auto& traffic = tab.traffic;

        const bool listening = ssc.listening;
        const bool connected = ssc.connected;
        const auto& counters = traffic.frozen ? traffic.held : ssc.diagnostics;

        ImGui::PushID(slot);
        ImGui::TextWrapped("Slot %d · %s", slot, ssc.vsDriveActive ? "ADTPro Server active" :
                           ssc.hayes ? (connected ? "Hayes online" : "Hayes ready") : connected ? "Client connected" : listening ? "Waiting for client" : "Listener stopped");
        const auto& lines = ssc.diagnostics.lines;
        if (ssc.diagnostics.baud > 0)
            ImGui::Text("%.1f baud", ssc.diagnostics.baud);
        else ImGui::TextDisabled("Baud not configured");
        ImGui::TextWrapped("CTS %s · DSR %s · DCD %s",
                           lines.cts ? "on" : "off", lines.dsr ? "on" : "off",
                           lines.dcd ? "on" : "off");
        ImGui::TextWrapped("RX %llu B · TX %llu B%s",
                           static_cast<unsigned long long>(counters.bytesRx),
                           static_cast<unsigned long long>(counters.bytesTx),
                           traffic.frozen ? " (frozen)" : "");
        if (ImGui::BeginTabBar("##serial_views")) {
            if (ImGui::BeginTabItem("Traffic")) {
                auto& view = traffic;
                const auto now = std::chrono::steady_clock::now();
                if (ImGui::Checkbox("Freeze traffic", &view.frozen)) {
                    if (view.frozen) {
                        view.held = ssc.diagnostics;
                        view.heldAt = now;
                    } else {
                        view.held = {};
                    }
                }
                ImGui::SetNextItemWidth(8.0f * ImGui::GetFontSize());
                ImGui::Combo("Direction", &view.direction, "Both\0RX to Apple\0TX from Apple\0");
                ImGui::SetNextItemWidth(8.0f * ImGui::GetFontSize());
                ImGui::Combo("Display", &view.encoding, "Text\0Hex\0");
                const auto& sample = view.frozen ? view.held : ssc.diagnostics;
                const auto reference = view.frozen ? view.heldAt : now;
                const bool noRx = sample.rx.empty() || view.direction == 2;
                const bool noTx = sample.tx.empty() || view.direction == 1;
                if (noRx && noTx) ImGui::TextDisabled("No traffic for this direction.");
                else if (ImGui::BeginTable("##serial_traffic", 3,
                                           ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg,
                                           ImVec2(0, std::max(ImGui::GetContentRegionAvail().y,
                                                             3 * ImGui::GetTextLineHeightWithSpacing())))) {
                    ImGui::TableSetupColumn("Ago (s)");
                    ImGui::TableSetupColumn("Direction");
                    ImGui::TableSetupColumn("Byte");
                    ImGui::TableSetupScrollFreeze(0, 1);
                    ImGui::TableHeadersRow();
                    auto rx = sample.rx.rbegin();
                    auto tx = sample.tx.rbegin();
                    if (view.direction == 1) tx = sample.tx.rend();
                    if (view.direction == 2) rx = sample.rx.rend();
                    while (rx != sample.rx.rend() || tx != sample.tx.rend()) {
                        const bool incoming = tx == sample.tx.rend() ||
                            (rx != sample.rx.rend() && rx->time > tx->time);
                        const auto& byte = incoming ? *rx++ : *tx++;
                        ImGui::TableNextColumn();
                        ImGui::Text("%.3f", std::chrono::duration<double>(reference - byte.time).count());
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(incoming ? "RX" : "TX");
                        ImGui::TableNextColumn();
                        if (view.encoding == 1) ImGui::Text("$%02X", byte.value);
                        else {
                            const int printable = byte.value;
                            if (printable >= 32 && printable <= 126) ImGui::Text("%c", printable);
                            else if (printable == '\r') ImGui::TextUnformatted("CR");
                            else if (printable == '\n') ImGui::TextUnformatted("LF");
                            else ImGui::TextDisabled("$%02X", byte.value);
                        }
                    }
                    ImGui::EndTable();
                }
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Configuration")) {
#ifdef __EMSCRIPTEN__
                // The host telnet bridge is compiled out under WASM
                // (SuperSerialCard::startListening() is a no-op — no TCP sockets in
                // the browser sandbox, see SuperSerialCard.cpp). The ACIA itself is
                // still emulated, so PR#n output still flows into the TX counter /
                // recent traffic below. Grey out the listener controls rather than
                // hide them, so the panel reads honestly.
                (void)listening; (void)connected;
                ImGui::BeginDisabled();
                ImGui::SetNextItemWidth(120);
                ImGui::InputInt("TCP port", &portDraft, 0, 0);
                ImGui::SameLine();
                ImGui::Button("Start listener");
                ImGui::EndDisabled();
                ImGui::TextDisabled("Telnet bridge unavailable in the browser build.");
#else
                if (ssc.vsDriveActive) ImGui::BeginDisabled();
                ImGui::BeginDisabled(listening);
                ImGui::SetNextItemWidth(120);
                ImGui::InputInt("TCP port", &portDraft, 0, 0);
                ImGui::EndDisabled();
                if (portDraft < 1)     portDraft = 1;
                if (portDraft > 65535) portDraft = 65535;

                ImGui::SameLine();
                if (!listening) {
                    if (ImGui::Button("Start listener")) {
                        // Whether the bind succeeded is not known here — the
                        // coordinator reports it back after applying.
                        cmd.requestStart = true;
                        cmd.port = static_cast<uint16_t>(portDraft);
                    }
                } else {
                    if (ImGui::Button(ssc.hayes ? "Stop modem" : "Stop listener")) cmd.requestStop = true;
                }

                if (!listening) {
                    ImGui::SetNextItemWidth(220);
                    ImGui::InputText("BBS host", tab.host, sizeof tab.host, ImGuiInputTextFlags_CharsNoBlank);
                }
                if (!listening)
                    ImGui::TextWrapped("The Apple II can call this BBS until you stop the modem.");
                if (!listening && ImGui::Button("Start Hayes modem")) {
                    cmd.hayesHost = tab.host;
                    cmd.requestStart = cmd.hayes = true;
                    cmd.port = static_cast<uint16_t>(portDraft);
                }
                if (ssc.vsDriveActive) ImGui::EndDisabled();
                if (ssc.hayes) {
                    ImGui::TextWrapped("ATDT1 calls %s:%d. Pause 1 s before and after +++, then ATH.", ssc.hayesHost.c_str(), ssc.port);
                } else if (ssc.vsDriveActive) {
                    // Said once, below ("POM2's ADTPro Server is on this port").
                } else if (listening) {
                    ImGui::TextWrapped("Connect from a host terminal:");
                    ImGui::TextWrapped("  telnet 127.0.0.1 %d", ssc.port);
                    ImGui::TextWrapped("In the Apple II:  PR#%d  (or IN#%d for input)",
                        slot, slot);
                } else {
                    ImGui::TextDisabled("Click Start, then telnet to the port to "
                                        "bridge I/O between your host shell and "
                                        "the Apple II.");
                }
#endif

                ImGui::Separator();
                bool raw = ssc.rawMode;
                if (ssc.vsDriveActive) ImGui::BeginDisabled();
                if (ImGui::Checkbox("Raw mode (8-bit binary)", &raw)) {
                    cmd.requestRawMode = true;
                    cmd.rawMode = raw;
                }
                if (ssc.vsDriveActive) ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::TextDisabled("(?)");
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Off: stock telnet — IAC ($FF) negotiation\n"
                                      "swallowed + CR/LF normalised to CR.\n"
                                      "On: every byte forwarded verbatim. Use for\n"
                                      "XMODEM / Kermit / ADTPro / any binary protocol.");
                }

                // POM2's ADTPro server (VSDrive, the client's transfers,
                // Speediboot) has its own window since 2026-12-08: this
                // card's panel only says when it is the port's transport.
                // Not in the browser: no host serial port and no worker
                // thread there, so neither server can start (the panel is
                // hidden from the menus for the same reason).
#ifndef __EMSCRIPTEN__
                ImGui::Separator();
                if (ssc.vsDriveActive)
                    ImGui::TextWrapped("POM2's ADTPro Server is on this port.");
                if (ImGui::Button("ADTPro Server..."))
                    show(pom2::PanelId::AdtProServer) = true;
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Disk transfers, VSDrive volumes and Speediboot for the\n"
                                      "Apple II in POM2 (or a real one): Tools > ADTPro Server.");
#endif

                if (ssc.vsDriveActive) ImGui::BeginDisabled();
                bool tap = ssc.printerTap;
                if (ImGui::Checkbox("Feed ImageWriter printer", &tap)) {
                    cmd.requestPrinterTap = true;
                    cmd.printerTap = tap;
                }
                ImGui::SameLine();
                ImGui::TextDisabled("(?)");
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Mirror every transmitted byte into the\n"
                                      "host-side ImageWriter II (the //c's real\n"
                                      "printer port is this serial card — slot 1\n"
                                      "taps by default). A plugged parallel\n"
                                      "Printer card or Grappler+ takes priority.");
                }

                if (!ssc.builtInPort) {
                    // SW1:5-6 (MAME a2ssc.cpp:118-122 @ mame0289), in the order of their values.
                    static const char* kModes[] = {
                        "Communications", "SIC P8 emulation", "Printer",
                        "SIC P8A emulation" };
                    int mode = ssc.mode & 0x03;
                    ImGui::SetNextItemWidth(180);
                    if (ImGui::Combo("Mode (SW1-5/6)", &mode, kModes, 4)) {
                        cmd.requestMode = true;
                        cmd.mode = static_cast<std::uint8_t>(mode);
                    }
                    ImGui::SameLine();
                    ImGui::TextDisabled("(?)");
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip(ssc.firmwareLoaded
                            ? "The card's mode switches, read by the Apple\n"
                              "firmware on PR#n. Printer mode also feeds the\n"
                              "ImageWriter; the other modes stop feeding it."
                            : "The card's mode switches. POM2's own slot ROM\n"
                              "ignores them (roms/ssc_341-0065-a.bin is missing),\n"
                              "but Printer mode still feeds the ImageWriter.");
                    }
                    ImGui::TextWrapped("DIP switches: DSW1 $%02X · DSW2 $%02X "
                                       "($C0%X1 / $C0%X2)", ssc.dsw1, ssc.dsw2,
                                       8 + slot, 8 + slot);
                }

                {
                    // SuperSerialCard::Cable, in enum order.
                    static const char* kCables[] = {
                        "Auto (telnet peer or printer tap)", "Nothing plugged in",
                        "Printer, ready", "Printer, offline", "Modem",
                        "Null-modem (computer)" };
                    int cable = ssc.cable < 6 ? ssc.cable : 0;
                    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x * 0.70f, 240.0f));
                    if (ImGui::Combo("Cable", &cable, kCables, 6)) {
                        cmd.requestCable = true;
                        cmd.cable = static_cast<std::uint8_t>(cable);
                    }
                    ImGui::SameLine();
                    ImGui::TextDisabled("(?)");
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("What the 6551's DCD, DSR and CTS inputs see.\n"
                                          "A printer drives DCD and DSR from its DTR:\n"
                                          "offline, it drops them and the firmware\n"
                                          "waits. With nothing plugged in, CTS is\n"
                                          "inactive too and no byte leaves the card.");
                    }
                }
                if (ssc.vsDriveActive) ImGui::EndDisabled();

                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::PopID();
        // Falling off the end of a value-returning lambda is UB. It has been
        // doing so since this panel got its snapshot/command boundary, and it
        // worked only because NRVO happened to build `cmd` in the caller's
        // return slot — the panel's start/stop, port, raw-mode and printer-tap
        // commands all rode on that. -Werror is what turned it up.
        return cmd;
    };

    // One acquisition for every tab's data, taken before any of them render.
    const auto ports = devicePanelCoordinator_->captureSerialCards();
    pom2::DevicePanelCoordinator::SerialCommand cmd;
    if (ports.empty()) {
        ImGui::TextWrapped("No serial card installed. Open Devices → Slot Configuration.");
    } else if (ports.size() == 1) {
        cmd = renderOne(ports[0]);
    } else if (ImGui::BeginTabBar("##sscTabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
        // //c convention: sl1 = printer port, sl2 = modem port. Other
        // profiles just label by slot number.
        for (const Serial& port : ports) {
            const int slot = port.slot;
            std::string tab;
            if (port.builtInPort && slot == 1) tab = "Printer port (slot 1)";
            else if (port.builtInPort && slot == 2) tab = "Modem port (slot 2)";
            else tab = "Slot " + std::to_string(slot);
            if (ImGui::BeginTabItem(tab.c_str())) {
                cmd = renderOne(port);
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }

    // Applied once, after every tab has rendered: the coordinator re-resolves
    // the card under the machine lock, so a slot rebuild between the snapshot
    // and here means the command is dropped rather than written to a freed
    // card. A failed bind is reported back rather than guessed at.
    if (!cmd.empty()) {
        const auto r = devicePanelCoordinator_->applySerial(cmd);
        if (r.startAttempted && !r.startSucceeded) {
            tapeStatusMessage = cmd.hayes ? "Cannot start modem. Check the BBS hostname and TCP port."
                : r.error.empty()
                ? "SSC slot " + std::to_string(cmd.slot) + ": bind failed (port busy?)"
                : "ADTPro Server: " + r.error;
            tapeStatusUntil   = lastFrameTime + 4.0;
        }
    }

    ImGui::End();
}

void MainWindow::startDeferredSscListeners()
{
    if (pendingSscListeners_.empty()) return;
    std::vector<std::pair<int, uint16_t>> listeners;
    listeners.swap(pendingSscListeners_);
    for (const auto& [slot, port] : listeners) {
        // Same topology read as startDeferredFujiNetLinks: this thread is the
        // only SlotBus writer (a session load queues these with the CPU
        // worker running: the card's state is changed under the lock below).
        auto* card = dynamic_cast<SuperSerialCard*>(
            controller->memory().slotBus().peripheral(slot));
        if (!card) continue;
        if (port == 0) {
#ifndef __EMSCRIPTEN__
            const std::string suffix = "_slot" + std::to_string(slot);
            std::array<std::string, 2> paths{
                settings->getString("vsdrive_path1" + suffix, ""),
                settings->getString("vsdrive_path2" + suffix, "")};
            std::array<bool, 2> readOnly{
                settings->getBool("vsdrive_read_only1" + suffix, false),
                settings->getBool("vsdrive_read_only2" + suffix, false)};
            // The whole ADTPro server, as the window starts it: the volumes,
            // the folder (adtpro_folder, else POM2's ADTPro folder) and the
            // Speediboot files.
            pom2::AdtEngine::Config adt;
            adt.volumes = paths;
            adt.readOnly = readOnly;
            adt.folder = settings->getString("adtpro_folder", "");
            if (adt.folder.empty()) adt.folder = pom2::defaultAdtFolder();
            std::string error;
            adt.bootstrap = pom2::loadAdtBootstrapFiles(error);
            error.clear();
            auto transport = pom2::makeAdtTransport(*card, adt, error);
            if (!transport) {
                pom2::log().warn("ADTPro", "slot " + std::to_string(slot) +
                                  ": " + error);
                // Said where the user looks, not only in the log: the status
                // line now, and the ADTPro Server window when it is opened
                // (a volume moved or deleted since, or now also in a drive).
                const std::string said = "The ADTPro server saved for the serial port in slot " +
                                         std::to_string(slot) + " did not start: " + error;
                tapeStatusMessage = said;
                tapeStatusUntil = lastFrameTime + 12.0;
                pom2::AdtProServerPanel::postMachineNotice(said);
                continue;
            }
            {
                // Under the lock, as DevicePanelCoordinator::applySerial: after
                // a session load the machine is already running, and setMode
                // writes the DIP bytes the CPU thread reads.
                auto st = controller->lockState();
                card->setTransport(std::move(transport));
                card->setRawMode(true);
                card->setModemLinesTied(true);
                if (!card->builtInPort())
                    card->setMode(SuperSerialCard::Mode::Communications);
                card->setPrinterTap(false);
            }
            if (!card->startListening(0)) {
                pom2::log().warn("ADTPro", "slot " + std::to_string(slot) +
                                  ": the server did not start");
                tapeStatusMessage = "The ADTPro server saved for the serial port in slot " +
                                    std::to_string(slot) + " did not start.";
                tapeStatusUntil = lastFrameTime + 12.0;
                pom2::AdtProServerPanel::postMachineNotice(tapeStatusMessage);
            }
#endif
            continue;
        }
        if (!card->startListening(port))
            pom2::log().warn("SSC", "slot " + std::to_string(slot) +
                             ": listener not started on port " +
                             std::to_string(port) + " (bind failed?)");
    }
}
