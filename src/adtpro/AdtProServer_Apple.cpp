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

// The ADTPro Server window, step 3 — what to do on the Apple II, one task at
// a time — and Recent events. The rest of the window: AdtProServer_ImGui.cpp.

#include "adtpro/AdtProServer_ImGui.h"
#include "adtpro/AdtProServer_Widgets.h"

#include "adtpro/AdtGuestUdpBackend.h"
#include "imgui.h"

#include <algorithm>
#include <string>
#include <vector>

namespace pom2 {

using namespace adtui;

// ── 3  On the Apple II ─────────────────────────────────────────────────────

void AdtProServerPanel::drawOnTheApple(AdtMachineAccess& machine, const AdtMachinePort* port,
                                       const Live& live)
{
    section("3", "On the Apple II");
    // One task at a time. Until the user picks one it follows the server:
    // starting ADTPro until the Apple II has asked for anything, then
    // copying a disk to this computer — the usual next thing.
    int shown = taskChosen_ ? task_ : (live.haveStatus && live.status.requests > 0 ? 1 : 0);
    if (preview_ && preview_->task >= 0) shown = preview_->task;
    const char* const names[] = {"Start ADTPro", "Copy to this computer", "Copy to the Apple II",
                                 "Drives over the cable"};
    const char* const tips[] = {
        "Start ADTPro on an Apple II that has no ADTPro disk: it is sent over the cable.",
        "Copy a disk of the Apple II into a file of the disk folder (step 2).",
        "Copy a disk image of the disk folder (step 2) onto a disk of the Apple II.",
        "Use files of this computer as disk drives of the Apple II (VSDrive)."};
    const Palette& pal = palette();
    const ImVec4 accent = colour(pal.accent);
    for (int i = 0; i < 4; ++i) {
        if (i > 0) {
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            if (ImGui::GetContentRegionAvail().x < buttonWidth(names[i])) ImGui::NewLine();
        }
        const bool on = i == shown;
        if (on) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(accent.x * 0.55f, accent.y * 0.55f, accent.z * 0.55f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(accent.x * 0.65f, accent.y * 0.65f, accent.z * 0.65f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
        }
        if (ImGui::Button(names[i])) { task_ = i; taskChosen_ = true; }
        if (on) ImGui::PopStyleColor(3);
        tip(tips[i]);
    }
    ImGui::Spacing();
    ImGui::PushID(shown);
    switch (shown) {
    case 0:
        if (cable_ == Cable::Serial) {
            drawSpeediboot(machine, port, live.busy());
        } else if (cable_ == Cable::Cassette) {
            drawTapeBoot(machine, live);
        } else {
            // [D] ADTPro @ 3580637b: UDPTransport.supportsBootstrap is false.
            wrapped(colour(pal.text),
                    "ADTPro cannot be sent to an Apple II through the network: the Apple II has "
                    "to run the Ethernet version of ADTPro first.");
            bullet("With an ADTPro disk: start it and press E (ETHERNET) at its first question.");
            bullet("With no disk: choose the serial or the cassette cable in step 1 once, and send "
                   "ADTPro that way. The cassette cable can send the Ethernet version itself.");
        }
        break;
    case 1: drawCopySteps(port, true); break;
    case 2: drawCopySteps(port, false); break;
    default: drawDriveSteps(live.busy()); break;
    }
    ImGui::PopID();
}

// The cassette's way to start an Apple II that has nothing: the Monitor's
// own tape read, twice — ProDOS, then ADTPro.
// [D] ADTPro's bootstrapaudio.apt @ 3580637b, "Starting from bare metal":
// CALL -151, the read line, Return, send; a beep and the prompt, or ERR;
// 2003G for ProDOS, then the client the same way and 800G. The lines
// themselves come from AdtAudioBootFile (the files' real lengths).
void AdtProServerPanel::drawTapeBoot(AdtMachineAccess& machine, const Live& live)
{
    const Palette& pal = palette();
    ImGui::PushID("tape");
    dim("The Apple II needs no disk: ProDOS, then ADTPro, are played to it as sound, the way "
        "programs were once loaded from a cassette. An Apple II with 64 KB of memory.");
    static constexpr AdtAudioBoot kClients[] = {AdtAudioBoot::AudioClient, AdtAudioBoot::SerialClient,
                                                AdtAudioBoot::EthernetClient};
    const char* const clientNames[] = {"Cassette version - goes on with these two cables",
                                       "Serial version - for a serial cable afterwards",
                                       "Ethernet version - for an Uthernet card afterwards"};
    tapeClient_ = std::clamp(tapeClient_, 0, 2);
    // References into bootFiles_ (an array: they stay put).
    const BootFile& prodos = bootFile(AdtAudioBoot::ProDOS);
    const BootFile& client = bootFile(kClients[tapeClient_]);
    if (!prodos.ok || !client.ok) {
        wrapped(colour(pal.danger), "Not possible with this copy of POM2: " + (!prodos.ok ? prodos.error : client.error));
        dim("These files come with POM2's package. Install POM2 again to get them back.");
        ImGui::PopID();
        return;
    }
    const bool serving = live.busy();
    const bool onMachine = target_ == Target::Machine;
    const bool playing = onMachine ? live.link.sending : live.audio.playing;
    const auto play = [&](const char* id, AdtAudioBoot which, const BootFile& f) {
        const std::string label = "Play " + f.file.title + "  (" + duration(f.seconds) + ")##" + id;
        ImGui::BeginDisabled(!serving || playing);
        if (primaryButton(label.c_str()) && !preview_) {
            playError_.clear();
            const bool sent = onMachine ? machine.playCassette(f.file.bytes, playError_)
                                        : host_.sendAudioBootstrap(which, playError_);
            if (sent) { playTitle_ = f.file.title; playTotal_ = f.seconds; playSeen_ = false; }
        }
        ImGui::EndDisabled();
        tip(!serving ? "Start the server first (the button at the top)."
            : playing ? "Something is being played already: wait for it to end, or cancel it in the bar at the top."
                      : "Plays it to the Apple II. The bar at the top shows the progress.");
    };

    step(1, serving ? "The server is started." : "Start the server: the button at the top.");
    step(2, onMachine ? "Get the ] prompt with nothing loaded on the Apple II in POM2: eject the disk of "
                        "drive 1 (or be quick), restart it (F12) and press F11 - POM2's Ctrl-Reset - "
                        "before a disk loads. Then type:"
                      : "Switch the Apple II on and press Ctrl-Reset before a disk loads. Then type:");
    ImGui::Indent(stepIndent());
    keysBox("monitor", {{"CALL -151", "then press Return: the prompt becomes *"}}, "CALL -151\n");
    ImGui::Unindent(stepIndent());
    step(3, "ProDOS first. Type this line (0 is zero), press Return - the cursor disappears: the "
            "Apple II is listening - then click the button:");
    ImGui::Indent(stepIndent());
    keysBox("readprodos", {{prodos.file.readCommand(), "then press Return"}}, prodos.file.readCommand() + "\n");
    play("prodos", AdtAudioBoot::ProDOS, prodos);
    if (onMachine)
        dim("At the end the Apple II beeps and shows * again. If it shows ERR: press F11 (Ctrl-Reset), "
            "type CALL -151 again, and do this step again (click Cancel in the bar at the top first if the "
            "file is still waiting).");
    else
        dim("At the end the Apple II beeps and shows * again. If it shows ERR, or nothing: it did "
            "not hear well. Press Ctrl-Reset, type CALL -151 again, change the volume (step 1, and "
            "this computer's own), and do this step again.");
    ImGui::Unindent(stepIndent());
    step(4, "Start ProDOS. Type this; a * prompt comes back:");
    ImGui::Indent(stepIndent());
    keysBox("runprodos", {{prodos.file.runCommand(), "then press Return"}}, prodos.file.runCommand() + "\n");
    ImGui::Unindent(stepIndent());
    step(5, "Now ADTPro itself. Choose which one, type its line, press Return, then click the button:");
    ImGui::Indent(stepIndent());
    fillWidth();
    if (ImGui::BeginCombo("##client", clientNames[tapeClient_])) {
        for (int i = 0; i < 3; ++i)
            if (ImGui::Selectable(clientNames[i], i == tapeClient_)) tapeClient_ = i;
        ImGui::EndCombo();
    }
    keysBox("readclient", {{client.file.readCommand(), "then press Return"}}, client.file.readCommand() + "\n");
    play("client", kClients[tapeClient_], client);
    ImGui::Unindent(stepIndent());
    step(6, "After the beep, start ADTPro. Type this:");
    ImGui::Indent(stepIndent());
    keysBox("runclient", {{client.file.runCommand(), "then press Return"}}, client.file.runCommand() + "\n");
    if (!playError_.empty()) wrapped(colour(pal.danger), playError_);
    dim("Run inside POM2 on the unenhanced //e only. An Apple ][+ has the same tape code in its ROM, "
        "byte for byte, and was not run; the enhanced //e reads tapes through other code, which was "
        "not tried. And nothing here was tried on a real Apple II, nor through a real sound card.");
    dim("To keep ADTPro for next time: in ADTPro, press F (FORMAT) to format a blank disk, then "
        "R (RECEIVE) ADTPRO-2.1.0.DSK from the folder onto it. That disk starts ADTPro from then on.");
    ImGui::Unindent(stepIndent());
    ImGui::PopID();
}

void AdtProServerPanel::drawSpeediboot(AdtMachineAccess& machine, const AdtMachinePort* port,
                                       bool serving)
{
    const Palette& pal = palette();
    ImGui::PushID("speediboot");
    dim("The Apple II needs no disk: ProDOS and ADTPro are sent to it over the cable.");
    ImGui::SameLine();
    helpMark(kHelpSpeediboot);
    if (!bootstrap_) {
        wrapped(colour(pal.danger), "Not possible with this copy of POM2: " + bootstrapError_);
        dim("These files come with POM2's package. Install POM2 again to get them back.");
        ImGui::PopID();
        return;
    }
    const int slot = appleSlot(port);
    const bool iic = appleIsIIc(port);
    const int code = sscBaudCode(target_ == Target::Real ? bootBaud_ : 9600);
    const std::string in = "IN#" + std::to_string(slot);
    const std::string speed = std::to_string(code) + "B";
    // [D] ADTPro's bootstrap page @ 2.1.0, "Starting from bare metal": the
    // keystrokes, the Return a Super Serial Card needs and a //c does not,
    // the server's dialog, then Format and Receive the ADTPro disk.
    step(1, serving ? "The server is started." : "Start the server: the button at the top.");
    step(2, target_ == Target::Machine
                ? "Get the ] prompt with nothing loaded on the Apple II in POM2: eject the disk of "
                  "drive 1 (or be quick), restart it (F12) and press F11 - POM2's Ctrl-Reset - "
                  "before a disk loads."
                : "Switch the Apple II on and press Ctrl-Reset before a disk loads, to get the ] "
                  "prompt with nothing loaded. It needs 64 KB of memory.");
    step(3, "Type this on the Apple II:");
    ImGui::Indent(stepIndent());
    // The //c's PRINTER port (slot 1) takes its commands with Ctrl-I, not
    // Ctrl-A ([E] the //c's serial firmware, from memory; not run here):
    // the lines below are the modem port's.
    if (target_ == Target::Machine && port && port->builtIn && port->slot == 1)
        wrapped(colour(pal.warn),
                "This is the //c's printer port. ADTPro is used on the modem port: choose \"//c modem "
                "port (slot 2)\" in step 1. (The printer port takes its commands with Ctrl-I instead of "
                "Ctrl-A, and was not tried.)");
    keysBox("keys",
            {{in, "then press Return"},
             {"Ctrl-A", iic ? "hold Control and press A; a blinking ? appears"
                             : "hold Control and press A; the Apple II answers APPLE SSC:"},
             {speed, iic ? "no Return: the ? goes away" : "then press Return"}},
            in + "\nCtrl-A\n" + speed + "\n");
    ImGui::Unindent(stepIndent());
    step(4, "Then click here:");
    ImGui::Indent(stepIndent());
    ImGui::BeginDisabled(!serving);
    if (primaryButton("Send the start-up program")) {
        speedibootError_.clear();
        if (preview_) { /* the probe: nothing is sent */ }
        else if (target_ == Target::Real) host_.startLoader(speedibootError_);
        else if (AdtEngine* e = port ? machine.engine(port->slot) : nullptr) e->startLoader(speedibootError_);
        else speedibootError_ = "Start the server first.";
    }
    ImGui::EndDisabled();
    tip(serving ? "Types ADTPro's small loader into the Apple II through the cable (Speediboot)."
                : "Start the server first (the button at the top).");
    if (!speedibootError_.empty()) wrapped(colour(pal.danger), speedibootError_);
    ImGui::Unindent(stepIndent());
    step(5, "Wait. Lines of numbers scroll on the Apple II, then ProDOS and ADTPro load by "
            "themselves and ADTPro's menu appears.");
    ImGui::Indent(stepIndent());
    dim("If nothing happens: press Return a few times on the Apple II, type the lines of 3 "
        "again, then click the button of 4.");
    dim("To keep ADTPro for next time: in ADTPro, press F (FORMAT) to format a blank disk, then "
        "R (RECEIVE) ADTPRO-2.1.0.DSK (5.25\") or ADTPRO-2.1.0.PO (3.5\") from the folder onto it. "
        "That disk starts ADTPro from then on.");
    ImGui::Unindent(stepIndent());
    ImGui::PopID();
}

// ADTPro's own words, so that the user finds them on the Apple II's screen.
// [C] ADTPro's client @ 3580637b: its menu "(S)END (R)ECEIVE (D)IR (B)ATCH
// (C)D / (V)OLUMES CONFI(G) (F)ORMAT (?) (Q)UIT" and "FILENAME:"
// (messagesOrig.asm); "COMMS DEVICE" = "SSC SLOT 1".."7", "IIGS MODEM",
// "GENERIC SLOT 2" and "BAUD RATE" = 19200 / 115200 (prodos/serial/
// sermessages.asm, serconfigpro.asm; FindSlot looks for the port itself, a
// //c's among the cards); "ETHERNET SLOT", "CONFIGURE DHCP", "SERVER IP ADDR"
// (prodos/ethernet/ethmessages.asm); the disk's first question "(S)ERIAL
// (A)UDIO (E)THERNET" (prodos/startup.asm).
void AdtProServerPanel::drawCopySteps(const AdtMachinePort* port, bool toComputer)
{
    const bool onMachine = target_ == Target::Machine;
    const char* const key = cable_ == Cable::Ethernet ? "E (ETHERNET)"
                            : cable_ == Cable::Cassette ? "A (AUDIO)" : "S (SERIAL)";
    step(1, std::string(onMachine ? "Start ADTPro on the Apple II in POM2: boot ADTPRO-2.1.0.DSK (Disk "
                                    "Library, bundled disks)"
                                  : "Start ADTPro on the Apple II: boot your ADTPro disk") +
                " and press " + key + " at its first question - or start it with no disk: the first button above, Start ADTPro.");
    if (cable_ == Cable::Serial) {
        const int slot = appleSlot(port);
        const int speed = target_ == Target::Real ? baud_ : 115200;
        step(2, "ADTPro looks for the serial port by itself. If it does not connect, press G (CONFIG) "
                "and set COMMS DEVICE to SSC SLOT " + std::to_string(slot) +
                    (appleIsIIc(port) ? " (on a IIgs: IIGS MODEM)" : "") + " and BAUD RATE to " +
                    std::to_string(speed) + ".");
    } else if (cable_ == Cable::Ethernet) {
        step(2, std::string("The first time, press G (CONFIG): set ETHERNET SLOT to the Uthernet card's "
                            "slot and SERVER IP ADDR to ") +
                    (onMachine ? AdtGuestUdpBackend::serviceAddressText()
                               : "this computer's address (shown under step 1-2 once the server is started)") +
                    ", then accept the screen with Return.");
    } else {
        step(2, "Nothing to set in ADTPro: its cassette version uses the cassette sockets. Each "
                "exchange takes a few seconds: this cable is slow.");
    }
    if (toComputer) {
        step(3, "Put the disk to copy in the Apple II's drive and press S (SEND) in ADTPro.");
        step(4, "Choose the drive and give the file a name (FILENAME:). The disk arrives as a file "
                "in the disk folder of step 2, and the bar at the top shows the progress.");
    } else {
        step(3, "Put the disk file in the disk folder of step 2, if it is not there yet. In ADTPro, "
                "D (DIR) lists that folder.");
        step(4, "Put a blank disk in the Apple II's drive, press R (RECEIVE) in ADTPro, type the "
                "file's name and choose the drive. Everything on that disk is replaced.");
    }
}

void AdtProServerPanel::drawDriveSteps(bool serving)
{
    ImGui::PushID("drives");
    dim("A file on this computer becomes a disk drive of the Apple II, over the cable.");
    ImGui::SameLine();
    helpMark(kHelpVsDrive);
    // What is served (or would be): step 2's.
    for (std::size_t d = 0; d < 2; ++d) {
        const std::string& path = shownVolume_[d];
        const bool locked = shownReadOnly_[d];
        ImGui::BulletText("Drive %d:", static_cast<int>(d) + 1);
        ImGui::SameLine();
        if (path.empty()) dim("no file");
        else wrapped(colour(palette().text), fileName(path) + (locked ? "  (protected)" : ""));
        if (!path.empty()) tip(path.c_str());
    }
    step(1, "Choose the file of each drive in step 2 (the server must be stopped), then press "
            "Start at the top.");
    step(2, target_ == Target::Machine
                ? "On the Apple II in POM2, boot VDRIVE-2.1.0.DSK (Disk Library, bundled disks)."
                : "On the Apple II, boot the VSDrive disk: VDRIVE-2.1.0.DSK, in the disk folder, "
                  "once copied onto a real disk with ADTPro.");
    step(3, "ProDOS on the Apple II then sees the files as two more drives.");
    // docs/adt_server_plan.md §§ 2b, 4: what was run is the serial driver.
    if (cable_ == Cable::Ethernet)
        dim("Over Ethernet this was not tried: ADTPro's drive programs for the Uthernet cards "
            "were not run against this server, and the Uthernet II one cannot reach the Apple "
            "II inside POM2's server at all.");
    else if (cable_ == Cable::Cassette)
        dim("Over the cassette cable this was not tried.");
    if (!serving && shownVolume_[0].empty() && shownVolume_[1].empty())
        dim("No file is chosen yet.");
    ImGui::PopID();
}

// ── Recent events ──────────────────────────────────────────────────────────

void AdtProServerPanel::drawEvents(const Live& live)
{
    ImGui::Spacing();
    // An error opens the list by itself: it is where the reason is.
    if (live.state == AdtHost::State::Failed) ImGui::SetNextItemOpen(true, ImGuiCond_Appearing);
    if (preview_ && preview_->openFolds) ImGui::SetNextItemOpen(true);
    const std::string title = "Recent events (" + std::to_string(live.log.size()) + ")###events";
    if (!ImGui::CollapsingHeader(title.c_str())) { eventsShown_ = 0; return; }
    if (live.log.empty()) {
        dim("Nothing yet. What the server does is listed here once it is started.");
        return;
    }
    const float lines = static_cast<float>(std::clamp<std::size_t>(live.log.size() + 1, 3, 9));
    const float height = lines * ImGui::GetTextLineHeightWithSpacing() + 2 * ImGui::GetStyle().WindowPadding.y;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    if (ImGui::BeginChild("events", ImVec2(0, height),
                          ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders)) {
        ImGui::PushTextWrapPos(0.0f);
        for (const std::string& line : live.log) ImGui::TextUnformatted(capitalised(line).c_str());
        ImGui::PopTextWrapPos();
        // The newest line stays in view as lines arrive.
        if (live.log.size() != eventsShown_) ImGui::SetScrollHereY(1.0f);
        eventsShown_ = live.log.size();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    if (ImGui::SmallButton("Copy the events")) {
        std::string text;
        for (const std::string& line : live.log) text += line + "\n";
        ImGui::SetClipboardText(text.c_str());
    }
    tip("Copies these lines as text, to send with a question or a bug report.");
    if (live.haveStatus) {
        const AdtEngine::Status& s = live.status;
        std::string text = "Since Start: " + std::to_string(s.transfers) + " disk(s) copied, " +
                           std::to_string(s.requests) + " request(s) answered, " + std::to_string(s.dropped) +
                           " given up, " + std::to_string(s.bytesIn) + " byte(s) received, " +
                           std::to_string(s.bytesOut) + " sent.";
        // The cable's own counts.
        if (cable_ == Cable::Ethernet && target_ == Target::Real)
            text += " Network: " + std::to_string(live.udp.datagramsIn) + " message(s) in, " +
                    std::to_string(live.udp.datagramsOut) + " out, " + std::to_string(live.udp.refused) +
                    " refused, " + std::to_string(live.udp.truncated) + " cut short.";
        else if (cable_ == Cable::Cassette && target_ == Target::Real)
            text += " Sound: " + std::to_string(live.audio.packetsIn) + " message(s) in, " +
                    std::to_string(live.audio.packetsOut) + " out, " +
                    std::to_string(live.audio.checksumErrors) + " damaged.";
        else if (cable_ == Cable::Cassette)
            text += " Cassette: " + std::to_string(live.link.packetsIn) + " message(s) in, " +
                    std::to_string(live.link.packetsOut) + " out, " +
                    std::to_string(live.link.checksumErrors) + " damaged.";
        dim(text);
    }
}
} // namespace pom2
