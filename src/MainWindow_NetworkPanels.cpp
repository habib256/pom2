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
#include "AiControlServer.h"
#include "DevicePanelCoordinator.h"
#include "NetworkCardSettings.h"
#include "SessionLoadQueue.h"
#include "Settings.h"
#include "SlirpNetworkBackend.h"
#include "Uthernet_ImGui.h"
#include "imgui.h"

#include <cstdio>
#include <memory>
#include <string>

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
