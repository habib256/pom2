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

// MainWindow_DevicePanels — the ImGui bodies for the non-audio device panels:
// Ethernet (Uthernet I/II), the Super Serial card, the parallel printer, the
// ImageWriter tray and the AI control server panel. Moved out of
// MainWindow.cpp verbatim; none touch the anonymous-namespace helpers that
// keep the storage panels there. See the file-size ratchet.

#include "FilePathPicker.h"
#include "MainWindow.h"
#include "NetworkCardSettings.h"
#include "adtpro/AdtProServer_ImGui.h"
#include "DevicePanelCoordinator.h"
#include "EmulationController.h"

#include "SlotProvisioningCoordinator.h"
#include "SessionLoadQueue.h"
#include "SystemProfile.h"
#include "FujiNetCardFactory.h"
#include "FujiNet_ImGui.h"
#include "NetworkCoordinator.h"
#include "SerialPort.h"
#include "SpTransport.h"
#include "PrinterScreenDump.h"
#include "AiControlServer.h"
#include "AtomicFileReplace.h"
#include "FujiNetCard.h"
#include "ImageWriter_ImGui.h"
#include "Logger.h"
#include "PrinterFeedCursor.h"
#include "PrinterHistory.h"
#include "ResourcePaths.h"
#include "SlirpNetworkBackend.h"
#include "Uthernet_ImGui.h"
#include "GrapplerCard.h"
#include "ImageWriter.h"
#include "PrinterCard.h"
#include "PrinterCoordinator.h"
#include "PrinterMechanism.h"
#include "PrinterSoundDevice.h"
#include "Settings.h"
#include "SuperSerialCard.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "adtpro/AdtBootstrap.h"
#include "adtpro/AdtMachineTransport.h"

#include "imgui.h"
#include "Utf8Path.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>

// Ethernet (Uthernet I / II). Snapshot-under-lock → render → dispatch
// actions under the lock again, the LeChatMauve_ImGui pattern. The card
// pointers are non-owning (SlotBus owns the cards) and are nulled on
// every re-plug, so they are only ever dereferenced inside the lock.
void MainWindow::renderEthernetPanelWindow()
{
    if (!show(pom2::PanelId::Ethernet)) return;
    if (!ethernetPanel) ethernetPanel = std::make_unique<pom2::Uthernet_ImGui>();

    // Snapshot both NICs under one lock with the cards resolved inside it,
    // then apply whatever the frame asked for in a second one. The backend
    // choice and the slirp availability are host-side and need no lock.
    auto snap = devicePanelCoordinator_->captureEthernet();
    snap.slirpCompiledIn = pom2::slirpAvailable();
    snap.backendChoice   = settings->getString("ethernet_backend", "slirp");

    const auto action =
        ethernetPanel->render("Ethernet###ethernetPanel", show(pom2::PanelId::Ethernet), snap);

    devicePanelCoordinator_->applyEthernet(action);
}

void MainWindow::renderSscPanelWindow()
{
    if (!show(pom2::PanelId::Ssc)) return;

    ImGui::SetNextWindowSize(ImVec2(480, 320), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Super Serial###sscPanel", &show(pom2::PanelId::Ssc))) {
        ImGui::End();
        return;
    }

    struct TrafficView {
        bool frozen = false;
        int direction = 0;
        int encoding = 0;
        SuperSerialCard::SerialDiagnostics held;
        std::chrono::steady_clock::time_point heldAt{};
    };
    static std::map<int, TrafficView> trafficViews;
    static uint32_t trafficGeneration = mediaPanelSeedGen_;
    if (trafficGeneration != mediaPanelSeedGen_) {
        trafficGeneration = mediaPanelSeedGen_;
        trafficViews.clear();
    }

    // One panel hosts every plugged SSC under a tab bar. //c boots with
    // two (printer + modem); other profiles typically run zero or one.
    // Per-slot port-input state lives in a static map so each tab keeps
    // its own draft port number across frames.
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
        static std::map<int, int> portDrafts;
        struct BbsDraft { char host[254] = "127.0.0.1"; };
        static std::map<int, BbsDraft> bbsDrafts;
        // Re-seed on a profile switch / slot rebuild. `portDrafts` is a
        // function-local static keyed by SLOT, so after a rebuild it handed
        // the NEW card in slot 2 the OLD card's draft port — the field showed
        // a number the card had never listened on, and "Start listener" bound
        // it. mediaPanelSeedGen_ is the same generation counter the media
        // panel's path buffers use for exactly this.
        static uint32_t seedGen = 0;
        if (seedGen != mediaPanelSeedGen_) {
            seedGen = mediaPanelSeedGen_;
            portDrafts.clear();
            bbsDrafts.clear();
        }
        auto it = portDrafts.find(slot);
        if (it == portDrafts.end()) {
            portDrafts[slot] = ssc.port ? ssc.port
                : SuperSerialCard::kDefaultPort;
            it = portDrafts.find(slot);
        }
        int& portDraft = it->second;

        const bool listening = ssc.listening;
        const bool connected = ssc.connected;
        auto& traffic = trafficViews[slot];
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

                auto& bbs = bbsDrafts[slot];
                if (!listening) {
                    ImGui::SetNextItemWidth(220);
                    ImGui::InputText("BBS host", bbs.host, sizeof bbs.host, ImGuiInputTextFlags_CharsNoBlank);
                }
                if (!listening)
                    ImGui::TextWrapped("The Apple II can call this BBS until you stop the modem.");
                if (!listening && ImGui::Button("Start Hayes modem")) {
                    cmd.hayesHost = bbs.host;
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
                    // SW1:5-6 (MAME a2ssc.cpp:118-122), in the order of their values.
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

void MainWindow::renderPrinterPanelWindow()
{
    if (!show(pom2::PanelId::Printer)) return;
    // One acquisition for the whole panel: plugged state, slot, byte count,
    // truncation flag and the spool text. This used to read the spool through
    // a bare alias while the CPU thread appended to it — the comment below
    // claimed the lock was held everywhere it was touched, and it was not.
    const auto printerPanel =
        printerCoordinator_->capturePrinterPanel(*controller);
    if (!printerPanel.plugged) return;

    ImGui::SetNextWindowSize(ImVec2(560, 420), ImGuiCond_FirstUseEver);
    const std::string title = "Parallel printer (slot " +
        std::to_string(printerPanel.slot) + ")###printerPanel";
    if (!ImGui::Begin(title.c_str(), &show(pom2::PanelId::Printer))) {
        ImGui::End();
        return;
    }

    const size_t nBytes = printerPanel.bytesWritten;
    ImGui::Text("Spool: %zu byte%s", nBytes, nBytes == 1 ? "" : "s");
    ImGui::SameLine();
    ImGui::TextDisabled("— PR#%d from BASIC sends output here",
                        printerPanel.slot);
    if (printerPanel.spoolTruncated) {
        ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.2f, 1.0f),
            "Preview/save retains only the newest %zu bytes; older output "
            "was already streamed to the virtual printer.",
            PrinterCard::kMaxSpoolBytes);
    }

    ImGui::Separator();

    // Auto-suggest a timestamped path on first open so the user can hit
    // Save without typing anything. printerSavePath persists across saves
    // within a session — the user can edit it freely.
    if (printerSavePath.empty()) {
        const std::time_t t = std::time(nullptr);
        // localtime_r, not localtime: the latter hands back a shared static
        // `tm`, and ClockCard converts times of its own on the CPU thread (a
        // ProDOS timestamp under stateMutex). Same split as NoSlotClock.
        std::tm tm{};
#if defined(_WIN32)
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
        printerSavePath = pom2::utf8(pom2::userDataDir() / "printouts" /
                           pom2::fsPath(std::string("spool-") + stamp + ".txt"));
    }

#ifdef __EMSCRIPTEN__
    char buf[512];
    std::snprintf(buf, sizeof(buf), "%s", printerSavePath.c_str());
    // No persistent host filesystem in the browser build: a "Save as .txt"
    // would land in MEMFS and vanish on reload, with no download path. Grey
    // the controls out — the live spool preview below still works (PR#n
    // output is captured), and "Clear spool" still resets the buffer.
    ImGui::BeginDisabled();
    ImGui::SetNextItemWidth(-110);
    ImGui::InputText("##printerPath", buf, sizeof(buf));
    ImGui::SameLine();
    ImGui::Button("Save as .txt", ImVec2(100, 0));
    ImGui::EndDisabled();
    ImGui::TextDisabled("Saving to a file is unavailable in the browser build.");
#else
    ImGui::SetNextItemWidth(pom2::nativeFileDialogAvailable() ? -210 : -110);
    pom2::filePathInput("##printerPath", printerSavePath);
    pom2::browseFilePath(true, "Save printer spool", "txt", printerSavePath);
    ImGui::SameLine();
    if (ImGui::Button("Save as .txt", ImVec2(100, 0))) {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path p = pom2::fsPath(printerSavePath);
        if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
        // Unique per process AND per call, then scrutinised: a fixed
        // `<target>.pom2tmp` is the name every POM2 instance derives, and a
        // symlink or hard link planted there redirects this trunc onto
        // whatever it points at. Same discipline as every other write-back
        // (AtomicFileReplace.h) — this was the last caller skipping it.
        const fs::path tmp = pom2::tempSiblingPath(p);
        std::error_code prepEc;
        const bool tmpUsable = pom2::prepareTempPath(tmp, prepEc);
        std::error_code permEc;
        const fs::perms oldPerms = fs::status(p, permEc).permissions();
        const bool havePerms = !permEc;
        std::ofstream out;
        if (tmpUsable)
            out.open(tmp, std::ios::binary | std::ios::trunc);
        if (!tmpUsable) {
            printerLastSaveStatus = "Save failed: temp path unusable " +
                                    pom2::utf8(tmp) + ": " + prepEc.message();
        } else if (!out) {
            printerLastSaveStatus = "Save failed: cannot open " +
                                    pom2::utf8(p);
        } else {
            const std::string& text = printerPanel.spoolText;
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
            out.flush();
            out.close();
            if (!out) {
                printerLastSaveStatus = "Save failed: short write to " +
                                        pom2::utf8(tmp);
                fs::remove(tmp, ec);
            } else {
                if (havePerms) {
                    fs::permissions(tmp, oldPerms, ec);
                    ec.clear();
                }
                if (!pom2::replaceFileAtomic(tmp, p, ec)) {
                    printerLastSaveStatus = "Save failed: cannot replace " +
                                            pom2::utf8(p) + ": " + ec.message();
                    fs::remove(tmp, ec);
                } else {
                    printerLastSaveStatus = "Saved " +
                        std::to_string(text.size()) + " bytes → " + pom2::utf8(p);
                }
            }
        }
    }

    if (!printerLastSaveStatus.empty()) {
        ImGui::TextDisabled("%s", printerLastSaveStatus.c_str());
    }
#endif

    if (ImGui::Button("Clear spool")) {
        printerCoordinator_->clearPrinterPanelSpool(*controller,
                                                    printerPanel.slot);
        printerLastSaveStatus.clear();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(host-side buffer only — does NOT touch the Apple II)");

    ImGui::Separator();
    ImGui::TextDisabled("Preview (high bit stripped, CR → LF):");

    // Taken with the rest of the panel state, under one lock.
    const std::string& preview = printerPanel.spoolText;
    ImGui::BeginChild("##printerPreview", ImVec2(0, 0), true,
                      ImGuiWindowFlags_HorizontalScrollbar);
    if (preview.empty()) {
        ImGui::TextDisabled("(empty — try `PR#%d : PRINT \"HELLO\"` from BASIC)",
                            printerPanel.slot);
    } else {
        ImGui::TextUnformatted(preview.data(),
                               preview.data() + preview.size());
    }
    ImGui::EndChild();

    ImGui::End();
}

void MainWindow::pumpPostScript(const std::vector<uint8_t>& fresh)
{
    // Ask the interpreter for exactly the sheet the tray holds, so the page
    // that comes back blits 1:1 with no scaling.
    // Alongside the printouts, not in the system temp dir: the files are
    // the user's own job, they are removed as soon as the render is done,
    // and a scratch path inside POM2's own data dir is one the user can
    // find if an interpreter ever leaves something behind.
    postScriptSpooler_.setScratchDir(
        pom2::utf8(pom2::userDataDir() / "printouts" / "spool"));
    pom2::PrinterMechanism* mech = printerCoordinator_->mechanism();
    if (!mech) return;
    double machineNow = 0.0;
    {
        // The paper is the mechanism's, which the CPU thread advances: read
        // it under the printer's own lock (PrinterMechanism.h).
        auto lk = mech->lock();
        machineNow = mech->machineSeconds();
        postScriptSpooler_.setPageGeometry(imageWriter->currentPage().dpi,
                                           imageWriter->paperWidthIn(),
                                           imageWriter->paperLengthIn());
    }

    if (!fresh.empty()) {
        postScriptSpooler_.feed(fresh.data(), fresh.size());
        postScriptIdle_ = machineNow;
    } else if (postScriptSpooler_.pendingBytes() > 0 &&
               !postScriptSpooler_.busy()) {
        // A driver that ends its job by simply stopping. A serial line has no
        // end-of-file to notice, so the idle IS the signal — the machine's
        // idle: a pause or a breakpoint in mid-job cut it in two.
        if (machineNow - postScriptIdle_ >= kPostScriptIdleFlush) {
            postScriptIdle_ = machineNow;
            postScriptSpooler_.flushNow();
        }
    }

    pom2::PsRenderResult page;
    if (postScriptSpooler_.takeResult(page)) {
        if (page.ok) {
            // `showpage` is what finished this sheet, so eject it — that is
            // what puts it on the completed stack, into the PDF export and
            // into the print history, exactly like a form feed does for the
            // matrix heads. The lock is taken per sheet and the history
            // stores it after: a job of 65 sheets queued under one lock
            // passed PrinterHistory::kMaxQueued and lost its first page
            // (bug hunt 2026-12-09, round 2).
            const auto archiveRenderedPage = [&](const auto& rendered) {
                {
                    auto lk = mech->lock();
                    if (!imageWriter->adoptRenderedPage(rendered.gray.data(), rendered.w, rendered.h))
                        return;
                    imageWriter->ejectRenderedPage();
                    archiveNewPrinterPages();
                }
                commitPrinterArchive();
            };
            archiveRenderedPage(page);
            // …and a job may have said `showpage` more than once. Every
            // further sheet the interpreter drew gets the same treatment,
            // in order, so a multi-page document arrives whole instead of
            // as its first page plus a note. Each one is archived as it is
            // ejected: a job of up to 65 sheets would otherwise push all but
            // the last 32 off the page stack before the next frame's archive
            // pass saw them (bug hunt 2026-10-23).
            for (const auto& extra : page.more) archiveRenderedPage(extra);
            if (page.extraPages > 0) {
                tapeStatusMessage =
                    "LaserWriter: printed " +
                    std::to_string(page.extraPages + 1) + " pages";
                tapeStatusUntil = lastFrameTime + 6.0;
            }
        } else {
            tapeStatusMessage = "LaserWriter: " + page.error;
            tapeStatusUntil   = lastFrameTime + 8.0;
            pom2::log().warn("LaserWriter", page.error);
        }
    }
    commitPrinterArchive();      // the history's file work, the lock released

}

void MainWindow::pumpImageWriter()
{
    // The printer is downstream of the interface card, and since 2026-11-30
    // it runs on the MACHINE's time (PrinterMechanism.h): the CPU thread
    // hands it every byte the cards spool and advances its carriage and
    // platen by the beam's cycles, so it prints k times faster at xk, slows
    // in slow motion, stops while the machine is paused and ignores an
    // accelerator — and the BUSY / ACK a back-pressured guest polls drops at
    // the same emulated instant at any pacing. Until then this function fed
    // it and ticked it by ImGui's DeltaTime ("the guest can be paused,
    // turbo'd or rewound — the paper still moves at 250 cps"), which is the
    // host's time. What is left here is the host side: the sheets go to the
    // history, the trace to its file, the LaserWriter's PostScript to its
    // interpreter. Cheap enough to run unconditionally (the panel need not be
    // open — a printout should be waiting when the user opens the tray).
    if (!imageWriter) return;
    pom2::PrinterMechanism* mech = printerCoordinator_->mechanism();
    if (!mech) return;
    mech->setBackPressure(printerBackPressure);
    std::vector<uint8_t> fresh;
    bool postScript = false;
    {
        auto lk = mech->lock();
        archiveNewPrinterPages();
        imageWriter->flushTrace();
        postScript = imageWriter->modelProfile().lineage == pom2::IwLineage::PostScript;
        fresh = mech->takePostScript();
    }
    commitPrinterArchive();      // the history's file work, the lock released
    // The LaserWriter's PostScript mode forks the stream at the mechanism:
    // there is no parser to route to, the job goes to an external
    // interpreter, and the finished page comes back as a raster.
    if (postScript || !fresh.empty()) pumpPostScript(fresh);
}

namespace {
/// The stored page the printer panel asked to see, decoded with the
/// printer's lock released (renderImageWriterWindow). One window, one
/// panel: a file-scope cache.
struct HistoryPreview {
    enum State { Empty, Wanted, Ready, Failed };
    std::string          file;
    State                state = Empty;
    std::vector<uint8_t> rgba;
    int                  w = 0, h = 0;
};
HistoryPreview historyPreview;
} // namespace

void MainWindow::renderImageWriterWindow()
{
    if (!show(pom2::PanelId::ImageWriter) || !imageWriter || !imageWriterPanel) return;

    pom2::ImageWriter_ImGui::HostInfo host;
    int deferredCardDip = -1;
    std::string deferredErase;    // the history's file work, the lock released
    bool deferredClear = false;

    // There is one ImageWriter and up to three things that can feed it, so
    // pumpImageWriter() arbitrates: parallel cards outrank the SSC tap,
    // and PrinterCard outranks Grappler+. Slot Config lets a PrinterCard
    // and a Grappler+ coexist (different catalog keys, so its duplicate
    // check does not object), and the loser then feeds nothing at all —
    // silently, with paper that just stays blank. Name the losers.
    // The coordinator arbitrates and reports BOTH which source won and which
    // plugged sources are therefore feeding nothing — including the FujiNet
    // printer unit, which the hand-rolled list here never named, so a
    // FujiNet-only setup showed an unconnected printer instead of its source.
    const auto printerHost = printerCoordinator_->captureHost(*controller);
    const std::vector<std::string>& ignored = printerHost.ignoredSources;

    using SourceKind = pom2::PrinterCoordinator::SourceKind;
    host.haveSource = printerHost.source != SourceKind::None;
    switch (printerHost.source) {
        case SourceKind::PrinterCard:
            host.sourceLabel = "fed by Printer card, slot " +
                               std::to_string(printerHost.sourceSlot);
            break;
        case SourceKind::Grappler:
            host.sourceLabel = "fed by Grappler+, slot " +
                               std::to_string(printerHost.sourceSlot);
            break;
        case SourceKind::FujiNet:
            host.sourceLabel = "fed by FujiNet printer unit, slot " +
                               std::to_string(printerHost.sourceSlot);
            break;
        case SourceKind::Parallel:
            host.sourceLabel = "fed by parallel card, slot " +
                               std::to_string(printerHost.sourceSlot);
            break;
        case SourceKind::SuperSerial:
            host.sourceLabel = "fed by Super Serial (printer port), slot " +
                               std::to_string(printerHost.sourceSlot);
            break;
        case SourceKind::Serial6850:
            host.sourceLabel = "fed by CCS 7710 serial, slot " +
                               std::to_string(printerHost.sourceSlot);
            break;
        case SourceKind::None:
            break;
    }

    if (printerHost.grapplerPlugged) {
        // The Grappler's S1 printer-type switches decide which dialect of
        // escape codes its firmware emits — an Epson-configured card feeds
        // this ImageWriter Epson graphics commands, which come out as
        // noise. Surface it where the damage shows up.
        using PT = GrapplerCard::PrinterType;
        for (int i = 0; i <= 6; ++i) {
            const auto t = static_cast<PT>(i);
            host.cardDipOptions.push_back(
                { GrapplerCard::printerTypeName(t), i });
        }
        host.cardDipValue = printerHost.grapplerPrinterType;
        host.cardDipRecommended = static_cast<int>(PT::AppleDotMatrix);
        host.backPressure = printerBackPressure;
        host.onBackPressureChanged = [this](bool v) {
            printerBackPressure = v;
            if (auto* m = printerCoordinator_->mechanism()) m->setBackPressure(v);
        };
        // Applied after the panel, once the printer's lock is released: it
        // takes the machine's, and the order is machine -> printer, never
        // the reverse (PrinterMechanism.h). It re-resolves the card under
        // that lock before writing — the slot can have been rebuilt.
        host.onCardDipChanged = [&deferredCardDip](int v) { deferredCardDip = v; };
    }

    if (host.haveSource && !ignored.empty()) {
        host.sourceLabel += "  (not feeding: ";
        for (size_t i = 0; i < ignored.size(); ++i)
            host.sourceLabel += (i ? ", " : "") + ignored[i];
        host.sourceLabel += ")";
    }
    host.saveDir = pom2::utf8(pom2::userDataDir() / "printouts");

    // ── Print history (printer plan phase E) ─────────────────────────────
    // The panel lists and asks; the store stays here. Rebuilt each frame,
    // which is cheap — it is a few dozen rows of already-loaded metadata.
    if (printerHistory && printerHistory->isOpen()) {
        std::string writeErr;
        if (!printerHistory->pollWriteFailures(writeErr))
            pom2::log().warn("PrinterHistory", writeErr);
        host.historyDir = printerHistory->dir();
        host.history.reserve(printerHistory->size());
        for (const auto& p : printerHistory->pages()) {
            pom2::ImageWriter_ImGui::HostInfo::HistoryRow row;
            row.file    = p.file;
            row.savedAt = p.savedAt;
            row.printer = pom2::ImageWriter::modelName(
                static_cast<pom2::IwModel>(p.model));
            row.ribbon  = pom2::ImageWriter::ribbonName(
                static_cast<pom2::ImageWriter::Ribbon>(p.ribbon));
            row.job     = p.job;
            row.w       = p.w;
            row.h       = p.h;
            row.paperW  = p.paperW;
            row.paperL  = p.paperL;
            host.history.push_back(std::move(row));
        }
        // The history's file work — a PNG decode, an erase, a clear — runs
        // AFTER the printer's lock is released (below): the CPU thread waits
        // on that lock at its next strobe with the machine's lock held (bug
        // hunt 2026-12-09). The preview is decoded once and handed over on
        // the next frame; the panel waits for it (w = -1).
        host.loadHistoryPage = [](const std::string& file, std::vector<uint8_t>& rgba,
                                  int& w, int& h) {
            if (historyPreview.file == file && historyPreview.state != HistoryPreview::Wanted) {
                if (historyPreview.state == HistoryPreview::Failed) {
                    historyPreview = {};       // one-shot: the next click decodes again
                    w = 0;
                    return false;
                }
                rgba = historyPreview.rgba; w = historyPreview.w; h = historyPreview.h;
                return true;
            }
            historyPreview = {};
            historyPreview.file = file;
            historyPreview.state = HistoryPreview::Wanted;
            w = -1;
            return false;
        };
        host.onDeleteHistoryPage = [&deferredErase](const std::string& file) { deferredErase = file; };
        host.onClearHistory = [&deferredClear]() { deferredClear = true; };
    }
#ifdef __EMSCRIPTEN__
    host.canSaveFiles = false;   // MEMFS writes vanish on reload
#endif

    {
        // The paper is the mechanism's, advanced by the CPU thread: the panel
        // draws and edits it under the printer's lock (PrinterMechanism.h).
        // Nothing in the panel takes the machine's lock (see above).
        std::unique_lock<std::mutex> lk;
        if (auto* m = printerCoordinator_->mechanism()) lk = m->lock();
        imageWriterPanel->render(&show(pom2::PanelId::ImageWriter), *imageWriter, host);
    }
    // The dialog and the file work of a Save button, the printer's lock
    // released: the sheets were copied under it.
    imageWriterPanel->runPendingSave();
    // The history's file work, the printer's lock released.
    if (printerHistory && printerHistory->isOpen()) {
        std::string err;
        if (!deferredErase.empty()) {
            for (const auto& p : printerHistory->pages())
                if (p.file == deferredErase) {
                    if (!printerHistory->erase(p, err)) pom2::log().warn("PrinterHistory", err);
                    break;
                }
            if (historyPreview.file == deferredErase) historyPreview = {};
        }
        if (deferredClear) {
            if (!printerHistory->clear(err)) pom2::log().warn("PrinterHistory", err);
            historyPreview = {};
        }
        if (historyPreview.state == HistoryPreview::Wanted) {
            historyPreview.state = HistoryPreview::Failed;
            for (const auto& p : printerHistory->pages())
                if (p.file == historyPreview.file) {
                    if (printerHistory->loadRgba(p, historyPreview.rgba, historyPreview.w,
                                                 historyPreview.h, err))
                        historyPreview.state = HistoryPreview::Ready;
                    break;
                }
        }
    }
    if (deferredCardDip >= 0)
        printerCoordinator_->setGrapplerPrinterType(*controller, deferredCardDip);
}

void MainWindow::renderAiControlPanelWindow()
{
    if (!show(pom2::PanelId::AiControl)) return;

    ImGui::SetNextWindowSize(ImVec2(480, 320), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("AI Control (HTTP)", &show(pom2::PanelId::AiControl))) {
        ImGui::End();
        return;
    }

    const bool running = aiServer->isRunning();
    ImGui::Text("Status: %s", running ? "listening" : "stopped");
    if (running) {
        ImGui::SameLine();
        ImGui::TextDisabled("on 127.0.0.1:%u", aiServer->getPort());
    }
    ImGui::Text("Requests served: %llu",
                static_cast<unsigned long long>(aiServer->requestsServed()));
    {
        const std::string addr = aiServer->lastClientAddr();
        if (!addr.empty()) ImGui::Text("Last client: %s", addr.c_str());
    }

    ImGui::Separator();
    ImGui::SetNextItemWidth(120);
    ImGui::InputInt("TCP port", &aiPortInput, 0, 0);
    if (aiPortInput < 1)     aiPortInput = 1;
    if (aiPortInput > 65535) aiPortInput = 65535;

    const std::string& token = aiEnvToken_.empty() ? aiTokenInput : aiEnvToken_;
    char tokenBuf[128];
    std::snprintf(tokenBuf, sizeof(tokenBuf), "%s", aiTokenInput.c_str());
    ImGui::SetNextItemWidth(240);
    if (!aiEnvToken_.empty()) {
        ImGui::TextDisabled("Auth token: set by $POM2_AI_CONTROL_TOKEN");
    } else {
        if (ImGui::InputText("Auth token (empty = open)", tokenBuf, sizeof(tokenBuf)))
            aiTokenInput = tokenBuf;
        // To the running server only once the edit is done (focus left the
        // field): every keystroke used to be the live token, and the frame
        // the field was empty opened the server (bug hunt 2026-12-10).
        if (ImGui::IsItemDeactivatedAfterEdit())
            aiServer->setAuthToken(aiTokenInput);
    }
    // The field used to be the whole story: an empty box meant OPEN, and a
    // token short enough to type by hand was short enough to guess. Offer a
    // real one in one click, and say so when the typed one is too short —
    // the server's five-failures-in-five-seconds backoff slows a grind, it
    // does not survive a four-character secret.
    if (aiEnvToken_.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Generate")) {
            aiTokenInput = pom2::AiControlServer::generateToken();
            aiServer->setAuthToken(aiTokenInput);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("32 random characters from the platform CSPRNG.");
    }
    ImGui::SameLine();
    if (!running) {
        if (ImGui::Button("Start")) {
            // A panel click IS the persistent opt-in — from here on the
            // session's listener state is the user's, not the CLI's.
            aiControlFromCliOnly_ = false;
            // Re-attach in case slot cards were rebuilt by the slot config
            // panel since the last start — pointers may have moved.
            aiServer->attach(controller.get(), display.get(), primaryDiskII(), primaryHdvCard());
            aiServer->setAuthToken(token);
            if (!aiServer->start(static_cast<uint16_t>(aiPortInput))) {
                tapeStatusMessage = "AI Control: bind failed (port busy?)";
                tapeStatusUntil   = lastFrameTime + 4.0;
            } else {
                // The guest may not LISTEN on the port the server took (bug hunt 2026-12-09).
                auto st = controller->lockState();
                pom2::reserveOwnListenerPort(st.memory().slotBus(), pom2::AiControlServer::lastListenPort().load());
            }
        }
    } else {
        if (ImGui::Button("Stop")) {
            aiControlFromCliOnly_ = false;
            // A /session/load waits for THIS thread's next frame; joining
            // the server's worker first deadlocked the window for good.
            auto queue = controller->sessionLoadQueue();
            if (queue) queue->suspendRemote(true);
            aiServer->stop();
            if (queue) queue->suspendRemote(false);   // the worker is gone
        }
    }

    // Judged on the token the server enforces: one that is only whitespace is
    // open mode, and trailing spaces do not make a short one long enough.
    const std::string enforced = pom2::AiControlServer::normalizeToken(token);
    if (enforced.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f),
                           "Open mode: any local process can drive POM2.");
    } else if (enforced.size() < pom2::AiControlServer::kMinTokenLength) {
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.3f, 1.0f),
                           "Token is shorter than %zu characters — guessable.",
                           pom2::AiControlServer::kMinTokenLength);
    }

    ImGui::Separator();
    ImGui::TextWrapped(
        "Drive POM2 from an AI agent (or curl/Postman) via HTTP/1.1.");
    ImGui::Spacing();
    ImGui::TextDisabled("Example:");
    ImGui::TextWrapped("  curl http://127.0.0.1:%d/status", aiPortInput);
    ImGui::TextWrapped(
        "  curl -d '{\"text\":\"PRINT 1+1\\r\"}' http://127.0.0.1:%d/keyboard",
        aiPortInput);
    ImGui::TextWrapped(
        "  curl http://127.0.0.1:%d/screen.ppm -o screen.ppm",
        aiPortInput);
    if (!token.empty()) {
        ImGui::Spacing();
        ImGui::TextDisabled("Send 'X-POM2-Token: <token>' header on each request.");
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Endpoints: /status /reset /cpu /mem /keyboard /disk "
                        "/eject /disk/sync /snapshot/save /snapshot/load /session/save "
                        "/session/load /program/load /speed /screen.ppm /screen/text "
                        "/mouse /printer-port /slot-log /printer/spool");

    ImGui::End();
}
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
    auto  st  = controller->lockState();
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

    // Plugged with its transport CLOSED, then opened below with the lock
    // released: a TCP listen or a tty open under `stateMutex` blocks the CPU
    // worker and the window for as long as the host takes to answer.
    if (!plugFujiNetUnlocked(st, slot, serial, serialDevice, tcpPort, errOut,
                             /*startNow=*/false))
        return false;
    }   // release the state lock before touching the network

    pendingFujiNetSlots_.push_back(slot);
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

bool MainWindow::plugFujiNetUnlocked(const pom2::StateAccess& st,
                                     int slot, bool serial,
                                     const std::string& serialDevice,
                                     int tcpPort, std::string& errOut,
                                     bool startNow)
{
    auto& bus = st.memory().slotBus();
    auto card = pom2::makeFujiNetCard(
        slot, settings->getBool("uthernet_allow_loopback", false));
    card->setMemory(&st.memory());
    card->setCpu(&st.cpu());
    auto& link = card->transportLink();
    if (serial)
        link.setSerialMode(serialDevice, pom2::SerialPort::kDefaultBaud);
    else
        link.setTcpMode(static_cast<uint16_t>(tcpPort));

    // Only the CLI path starts the transport here, and it does so with the
    // lock NOT yet taken (see plugFujiNetFromCli); the rebuild path passes
    // false and opens it afterwards, because a listen()/open(tty) under
    // `stateMutex` stalls the CPU worker and the window for as long as the
    // host takes to answer.
    if (startNow) {
        std::string err;
        if (!link.start(err)) { errOut = err; return false; }
    }

    bus.plug(slot, std::move(card));
    // Session-only (CLI --fujinet / drag-and-drop): the live bus shows it,
    // the plan does not claim it.
    return true;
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

void MainWindow::startDeferredSscListeners()
{
    if (pendingSscListeners_.empty()) return;
    std::vector<std::pair<int, uint16_t>> listeners;
    listeners.swap(pendingSscListeners_);
    for (const auto& [slot, port] : listeners) {
        // Same topology read as startDeferredFujiNetLinks: this thread is the
        // only SlotBus writer and the CPU worker is stopped across every
        // rebuild that queues one of these.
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
                pom2::AdtProServerPanel::postMachineNotice(said);
                continue;
            }
            card->setTransport(std::move(transport));
            card->setRawMode(true);
            card->setModemLinesTied(true);
            if (!card->builtInPort())
                card->setMode(SuperSerialCard::Mode::Communications);
            card->setPrinterTap(false);
            if (!card->startListening(0)) {
                pom2::log().warn("ADTPro", "slot " + std::to_string(slot) +
                                  ": the server did not start");
                tapeStatusMessage = "The ADTPro server saved for the serial port in slot " +
                                    std::to_string(slot) + " did not start.";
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

// The caller holds the printer's lock (PrinterMechanism::lock): the sheets
// are ejected by the mechanism on the CPU thread.
void MainWindow::archiveNewPrinterPages()
{
    // Under the printer's lock: copy what was ejected, nothing more. The
    // history's file work is commitPrinterArchive's, with the lock released
    // (bug hunt 2026-12-09: it held the lock the CPU thread waits on).
    if (!imageWriter || !printerHistory || !printerHistory->isOpen()) return;

    const uint64_t ejected = static_cast<uint64_t>(imageWriter->sheetsEjected());
    if (ejected <= printerArchivedSheets_) return;

    // Which of those sheets are still on the stack: the ones whose ejection
    // serial is past the last one archived. The stack is capped and drops
    // blank sheets first, so it is no longer the last N ejected — taking
    // the last `missed` positions stored sheets already archived a second
    // time (bug hunt 2026-12-09). What is not found fell off the stack.
    const uint64_t missed = ejected - printerArchivedSheets_;
    uint64_t found = 0;
    for (size_t i = 0; i < imageWriter->completedPageCount(); ++i) {
        const pom2::ImageWriter::Page& page = imageWriter->completedPage(i);
        if (page.serial < printerArchivedSheets_) continue;
        ++found;
        // A sheet with nothing on it is not a printout. Archived, 200 form
        // feeds from the guest (`ESC H 0144`, `ESC R 999 FF`: 12 bytes, under
        // a second at Instant) evicted every real page of the durable
        // history (bug hunt 2026-11-18).
        if (page.blank) continue;
        if (!printerHistory->queuePage(page,
                                       static_cast<int>(imageWriter->model()),
                                       static_cast<int>(imageWriter->ribbon()),
                                       imageWriter->paperWidthIn(),
                                       imageWriter->paperLengthIn()))
            pom2::log().warn("PrinterHistory", "the history could not keep up: the oldest "
                             "sheet waiting to be stored was dropped");
    }
    if (found < missed) {
        pom2::log().warn("PrinterHistory",
            "archived " + std::to_string(found) + " of " +
            std::to_string(missed) + " ejected sheets — the rest had already "
            "fallen off the printer's page stack");
    }
    // Every reachable sheet is copied: a store that fails keeps its copies
    // queued (PrinterHistory::addQueued), not the printer's stack.
    printerArchivedSheets_ = ejected;
}

void MainWindow::commitPrinterArchive()
{
    if (!printerHistory || !printerHistory->isOpen() || printerHistory->queuedPages() == 0) return;
    // A store that refuses (directory unwritable, disk full) was retried on
    // every frame: an index read, a directory scan and a log line 60 times a
    // second, on the UI thread, until restart (bug hunt 2026-11-18). Once a
    // second, and one warning per run of failures.
    using Clock = std::chrono::steady_clock;
    static Clock::time_point retryAt{};
    static bool failing = false;
    if (failing && Clock::now() < retryAt) return;
    std::string err;
    if (!printerHistory->addQueued(err)) {
        if (!failing) pom2::log().warn("PrinterHistory", err + " (retrying every second)");
        failing = true;
        retryAt = Clock::now() + std::chrono::seconds(1);
        return;
    }
    failing = false;
}

void MainWindow::dumpScreenToPrinter()
{
    if (!imageWriter) return;

    // Snapshot the framebuffer under BOTH locks, exactly as saveScreenshot
    // does — `pixels()` can lazily run the composite demod, which writes
    // frame80 and races the AI control server's /screen handler otherwise.
    // Lock order stateMutex → demodMutex, never the other way.
    int w = 0, h = 0;
    std::vector<uint32_t> px;
    {
        std::lock_guard<std::mutex> lk(controller->stateMutex());
        std::lock_guard<std::mutex> demodLk(display->demodMutex());
        w = display->width();
        h = display->height();
        if (w > 0 && h > 0) {
            const uint32_t* src = display->pixels();
            px.assign(src, src + static_cast<size_t>(w) * h);
        }
    }
    if (px.empty()) return;

    // The dump goes in as BYTES, through the printer's own ESC G parser —
    // never painted onto the page. So it obeys the ribbon, the pacing and the
    // paper, lands in the tray and the PDF export, and cannot drift from what
    // a period driver would have produced. See PrinterScreenDump.h.
    // Each head has its own graphics grammar, so the dump has to be built
    // for the one actually fitted — the Epson wants ESC * with a binary count
    // and bit 7 as the top dot, the C. Itoh family ESC G with four ASCII
    // digits and bit 0.
    pom2::PrinterMechanism* mech = printerCoordinator_->mechanism();
    if (!mech) return;
    std::vector<uint8_t> stream;
    auto printerLock = mech->lock();
    const pom2::IwModelProfile head = imageWriter->modelProfile();
    if (head.lineage == pom2::IwLineage::EscP) {
        // ...and within the Epson lineage, `ESC *` is FX-generation. An
        // MX-80 has only `ESC K`, and would print an `ESC *` dump's data
        // bytes as text.
        const auto cmd = (head.escPFeatures & pom2::kEscPGraphicsStar)
                             ? pom2::EpsonDumpCmd::Star72
                             : pom2::EpsonDumpCmd::K60;
        const auto f = pom2::fitScreenDump(px.data(), w, h,
            cmd == pom2::EpsonDumpCmd::K60 ? pom2::DumpHead::EpsonK60 : pom2::DumpHead::EpsonStar);
        pom2::buildScreenDumpEpson(f.px.data(), f.w, f.h, f.w,
                                   printerDumpOptions_, stream, cmd);
    } else if (head.lineage != pom2::IwLineage::CItoh) {
        // The Diablo 630 and PostScript heads have no bit-image grammar to
        // build a dump in. An ImageWriter stream fed to them printed its
        // digits and column bytes as text, ejected a sheet per $0C byte into
        // the history, and left a top margin ~4" down for the next job
        // (Diablo `ESC T` per band; bug hunt 2026-11-07).
        tapeStatusMessage = "Print screen: this printer head has no graphics mode";
        tapeStatusUntil = lastFrameTime + 4.0;
        return;
    } else {
        // Put the pitch back once the picture is out: the dump selects its
        // own for the graphics density, and pitch persists into the next job.
        pom2::ScreenDumpOptions opts = printerDumpOptions_;
        if (head.lineage == pom2::IwLineage::CItoh)
            opts.restorePitch = static_cast<uint8_t>(imageWriter->pitchCommand());
        const auto f = pom2::fitScreenDump(px.data(), w, h, pom2::DumpHead::ImageWriter);
        pom2::buildScreenDumpImageWriter(f.px.data(), f.w, f.h, f.w, opts, stream);
    }
    printerLock.unlock();
    if (stream.empty()) return;

    // Into the mechanism at the machine's now, as a card's bytes would be:
    // the dump prints at the head's speed in the machine's time like any job.
    {
        auto st = controller->lockState();
        mech->queueHostBytes(st.memory(), stream.data(), stream.size());
    }
    show(pom2::PanelId::ImageWriter) = true;  // the user asked to print; show the paper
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
