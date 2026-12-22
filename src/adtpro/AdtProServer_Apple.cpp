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
#include <cstddef>
#include <cstdlib>
#include <ctime>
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
        if (target_ == Target::Machine && cable_ != Cable::Ethernet) {
            drawAutoStart(machine, port, live);
        } else if (cable_ == Cable::Serial) {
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

// The Apple II inside POM2: one button does what a person would — the
// server started if it is not, the keys typed, ADTPro sent — in the order
// AdtAutoStart keeps; only the ] prompt is left to the user (whose program
// may be running).
void AdtProServerPanel::drawAutoStart(AdtMachineAccess& machine, const AdtMachinePort* port, const Live& live)
{
    const Palette& pal = palette();
    const bool serial = cable_ == Cable::Serial;
    ImGui::PushID("autostart");
    dim(serial ? "ProDOS and ADTPro are sent to the Apple II in POM2 over its serial card: it needs no disk."
               : "ProDOS and ADTPro are played to the Apple II in POM2 through its cassette sockets: it "
                 "needs no disk.");
    // A cold boot, not F12: F12 is POM2's hard reset, which keeps RAM, and the
    // ROM's RESET then warm-starts through ($3F2) into whatever DOS or program
    // is loaded ([C] the //e and //c RESET handler tests the power-up byte
    // $3F4) — never "nothing loaded", which ADTPro asks for ([B]
    // bootstrap.apt:58-59 @ v_2_1_0). The three texts said F12 until
    // 2026-12-22.
    step(1, "Get the ] prompt with nothing loaded on the Apple II in POM2: eject the disk of drive 1 "
            "(or be quick), cold-boot it (the power button on the toolbar) and press F11 - POM2's "
            "Ctrl-Reset - before a disk loads.");
    static constexpr AdtAudioBoot kClients[] = {AdtAudioBoot::AudioClient, AdtAudioBoot::SerialClient,
                                                AdtAudioBoot::EthernetClient};
    const char* const clientNames[] = {"Cassette version - goes on with the cassette",
                                       "Serial version - for a serial card afterwards",
                                       "Ethernet version - for an Uthernet card afterwards"};
    tapeClient_ = std::clamp(tapeClient_, 0, 2);
    std::string blocked;
    if (!live.busy()) blocked = whyNotReady(machine, port);
    if (serial && !bootstrap_) blocked = "Not possible with this copy of POM2: " + bootstrapError_;
    // The //c's PRINTER port (slot 1) takes its commands with Ctrl-I, not
    // Ctrl-A ([B] Apple IIc Technical Reference Manual ch. 7, archive.org
    // OCR: "The serial port 1 command character is set as Control-I"; ch. 8:
    // port 2's is Control-A. Not run here):
    // what the button types is the modem port's.
    if (serial && port && port->builtIn && port->slot == 1)
        blocked = "This is the //c's printer port. ADTPro is used on the modem port: choose \"//c modem port "
                  "(slot 2)\" in step 1.";
    const BootFile* prodos = nullptr;
    const BootFile* client = nullptr;
    if (!serial) {
        step(2, "Choose which ADTPro the Apple II gets:");
        ImGui::Indent(stepIndent());
        fillWidth();
        if (ImGui::BeginCombo("##client", clientNames[tapeClient_])) {
            for (int i = 0; i < 3; ++i)
                if (ImGui::Selectable(clientNames[i], i == tapeClient_)) tapeClient_ = i;
            ImGui::EndCombo();
        }
        ImGui::Unindent(stepIndent());
        prodos = &bootFile(AdtAudioBoot::ProDOS);
        client = &bootFile(kClients[tapeClient_]);
        if (!prodos->ok || !client->ok)
            blocked = "Not possible with this copy of POM2: " + (!prodos->ok ? prodos->error : client->error);
    }
    step(serial ? 2 : 3, "Then click:");
    ImGui::Indent(stepIndent());
    const bool running = autoStart_.running();
    ImGui::BeginDisabled(running || !blocked.empty());
    const bool go = primaryButton("Start ADTPro on the Apple II in POM2");
    ImGui::EndDisabled();
    tip(!blocked.empty() ? "Not ready yet. " + blocked
        : running        ? std::string("It is under way: the line below says what it is doing.")
        : serial ? "Starts the server if it is not running, types IN#" + std::to_string(appleSlot(port)) +
                       " and Ctrl-A " + std::to_string(sscBaudCode(9600)) +
                       "B on the Apple II, then sends ProDOS and ADTPro over the serial card."
                 : std::string("Starts the server if it is not running, types CALL -151, plays ProDOS and starts "
                               "it, then plays ADTPro and starts it."));
    if (go && !preview_) {
        bool up = live.busy();
        if (!up) {
            up = startServer(machine, port);
            if (up && settingsNow_ && !readOnlyNow_) saveChoices(*settingsNow_, port);
        }
        if (up) {
            autoStartKey_ = std::to_string(static_cast<int>(cable_)) + ":" + std::to_string(port ? port->slot : 0);
            const double t = machine.machineSeconds();
            autoStart_.begin(serial ? AdtAutoStart::serial(appleSlot(port), sscBaudCode(9600), appleIsIIc(port))
                                    : AdtAutoStart::cassette(prodos->file, client->file, kClients[tapeClient_]),
                             t >= 0.0 ? t : ImGui::GetTime());
            followAutoStart(machine, port);
        }
    }
    if (autoStart_.running()) {
        wrapped(colour(pal.info), autoStart_.state() + "...");
        if (ImGui::SmallButton("Cancel")) stopAutoStart(machine, "");
        tip("Stops typing and sending: the keys not yet typed and a file still to be played are dropped. "
            "On the Apple II, press F11 (Ctrl-Reset) to get the prompt back.");
    } else if (!autoStart_.error().empty()) {
        wrapped(colour(pal.danger), autoStart_.error());
    } else if (autoStart_.finished()) {
        wrapped(colour(pal.ok), serial ? "Done: lines of numbers scroll on the Apple II, then ProDOS and ADTPro "
                                         "load by themselves and ADTPro's menu appears."
                                       : "Done: ADTPro is starting on the Apple II in POM2.");
    }
    dim(serial ? "About a minute. If nothing happens, press F11 on the Apple II, get the ] prompt again and "
                 "click once more."
               : "About " + duration((prodos ? prodos->seconds : 0.0) + (client ? client->seconds : 0.0) + 15.0) +
                     " of the machine's time - less at a faster speed (the speed menu).");
    dim("To keep ADTPro for next time: in ADTPro, press F (FORMAT) to format a blank disk, then "
        "R (RECEIVE) ADTPRO-2.1.0.DSK from the folder onto it. That disk starts ADTPro from then on.");
    ImGui::Unindent(stepIndent());
    ImGui::PopID();
}

// Once a frame (render): the one button's sequence goes on whatever the
// window shows, on the cable and slot it was started for.
void AdtProServerPanel::stopAutoStart(AdtMachineAccess& machine, const std::string& why)
{
    const bool cassette = autoStartKey_.rfind(std::to_string(static_cast<int>(Cable::Cassette)) + ":", 0) == 0;
    if (why.empty()) autoStart_.cancel();
    else autoStart_.fail(why);
    machine.clearKeys();
    if (cassette) {
        machine.cancelCassette();
        playTitle_.clear();
    }
}

void AdtProServerPanel::followAutoStart(AdtMachineAccess& machine, const AdtMachinePort* port)
{
    if (!autoStart_.running()) return;
    (void)port;
    const std::size_t colon = autoStartKey_.find(':');
    const bool serial = autoStartKey_.substr(0, colon) == std::to_string(static_cast<int>(Cable::Serial));
    const int slot = colon == std::string::npos ? 0 : std::atoi(autoStartKey_.c_str() + colon + 1);
    // Its server gone (Stop, the machine changed, the window closed): what
    // is left of the sequence would type into an Apple II nobody serves.
    const bool alive = serial ? machine.engine(slot) != nullptr : machine.cassette().serving;
    if (!alive) {
        stopAutoStart(machine, "Stopped: the server was stopped before ADTPro was started.");
        return;
    }
    struct Driver final : AdtAutoStart::Driver {
        AdtProServerPanel& panel;
        AdtMachineAccess&  machine;
        bool               serial;
        int                slot;
        Driver(AdtProServerPanel& p, AdtMachineAccess& m, bool s, int sl) : panel(p), machine(m), serial(s), slot(sl) {}
        bool type(const std::string& keys) override { return machine.typeKeys(keys); }
        std::size_t keysPending() override { return machine.keysPending(); }
        bool startLoader(std::string& error) override
        {
            AdtEngine* e = serial ? machine.engine(slot) : nullptr;
            if (!e) { error = "The server on the serial card is not running any more."; return false; }
            return e->startLoader(error);
        }
        bool play(AdtAudioBoot which, std::string& error) override
        {
            const BootFile& f = panel.bootFile(which);
            if (!f.ok) { error = f.error; return false; }
            if (!machine.playCassette(f.file.bytes, error)) return false;
            // The bar shows it as a file played by hand.
            panel.playTitle_ = f.file.title;
            panel.playTotal_ = f.seconds;
            panel.playSeen_ = false;
            return true;
        }
        bool playing() override { return machine.cassette().sending; }
        double now() override
        {
            const double t = machine.machineSeconds();
            return t >= 0.0 ? t : ImGui::GetTime();
        }
    } driver(*this, machine, serial, slot);
    // Stopped on an error (a refusal, a step past its limit): what it left
    // queued goes too, so that the next click starts clean.
    if (!autoStart_.advance(driver) && !autoStart_.error().empty()) stopAutoStart(machine, autoStart_.error());
}

// The cassette's way to start an Apple II that has nothing: the Monitor's
// own tape read, twice — ProDOS, then ADTPro.
// [B] ADTPro bootstrapaudio.apt:129-215 @ 3580637b, "Starting from bare
// metal" (2003G: also the 2.1.0 server's dialog, AdtAudioBootstrap.h):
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
                        "drive 1 (or be quick), cold-boot it (the power button on the toolbar) and press "
                        "F11 - POM2's Ctrl-Reset - before a disk loads. Then type:"
                      : "Switch the Apple II on and press Ctrl-Reset before a disk loads. Then type:");
    ImGui::Indent(stepIndent());
    keysBox("monitor", {{"CALL -151", "then press Return: the prompt becomes *"}});
    ImGui::Unindent(stepIndent());
    step(3, "ProDOS first. Type this line (0 is zero), press Return - the cursor disappears: the "
            "Apple II is listening - then click the button:");
    ImGui::Indent(stepIndent());
    keysBox("readprodos", {{prodos.file.readCommand(), "then press Return"}});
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
    keysBox("runprodos", {{prodos.file.runCommand(), "then press Return"}});
    ImGui::Unindent(stepIndent());
    step(5, "Now ADTPro itself. Choose which one, type its line, press Return, then click the button:");
    ImGui::Indent(stepIndent());
    fillWidth();
    if (ImGui::BeginCombo("##client", clientNames[tapeClient_])) {
        for (int i = 0; i < 3; ++i)
            if (ImGui::Selectable(clientNames[i], i == tapeClient_)) tapeClient_ = i;
        ImGui::EndCombo();
    }
    keysBox("readclient", {{client.file.readCommand(), "then press Return"}});
    play("client", kClients[tapeClient_], client);
    ImGui::Unindent(stepIndent());
    step(6, "After the beep, start ADTPro. Type this:");
    ImGui::Indent(stepIndent());
    keysBox("runclient", {{client.file.runCommand(), "then press Return"}});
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
    // [B] ADTPro bootstrap.apt:69-81 @ v_2_1_0 = 31227fe4, "Starting from
    // bare metal" (D. Schmidt's own page): the
    // keystrokes, the Return a Super Serial Card needs and a //c does not,
    // the server's dialog, then Format and Receive the ADTPro disk.
    step(1, serving ? "The server is started." : "Start the server: the button at the top.");
    step(2, target_ == Target::Machine
                ? "Get the ] prompt with nothing loaded on the Apple II in POM2: eject the disk of "
                  "drive 1 (or be quick), cold-boot it (the power button on the toolbar) and press "
                  "F11 - POM2's Ctrl-Reset - "
                  "before a disk loads."
                : "Switch the Apple II on and press Ctrl-Reset before a disk loads, to get the ] "
                  "prompt with nothing loaded. It needs 64 KB of memory.");
    step(3, "Type this on the Apple II:");
    ImGui::Indent(stepIndent());
    // The //c's PRINTER port (slot 1) takes its commands with Ctrl-I, not
    // Ctrl-A ([B] Apple IIc Technical Reference Manual ch. 7, archive.org
    // OCR: "The serial port 1 command character is set as Control-I"; ch. 8:
    // port 2's is Control-A. Not run here):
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
             {speed, iic ? "no Return: the ? goes away" : "then press Return"}});
    ImGui::Unindent(stepIndent());
    // Speediboot's loader talks at 115200 (kHelpSpeed, [C] grub2main.asm
    // :231-232 @ v_2_1_0): at another run speed its requests are garbage.
    if (target_ == Target::Real && baud_ != 115200)
        wrapped(colour(pal.warn), "Set the speed to 115200 in step 1 first: ADTPro's start-up program "
                                  "talks at that speed.");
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

namespace {

// This computer's time of day, "14:07:31": when a line was seen arrive.
std::string clockNow()
{
    const std::time_t t = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    char text[16];
    std::strftime(text, sizeof text, "%H:%M:%S", &local);
    return text;
}

} // namespace

// The log is a list the server caps by dropping its oldest lines: what is
// new this frame is what follows the part of last frame's list that is still
// there. Each new line gets the time it was seen; lines that were there when
// this window (or this Apple II, this cable) was first shown have none.
void AdtProServerPanel::followEvents(const std::vector<std::string>& log, const std::string& key)
{
    if (key != eventKey_ || preview_) {
        // The probe's lines all get one made-up time, to show the column.
        eventKey_ = key;
        eventLines_ = log;
        eventTimes_.assign(log.size(), preview_ ? std::string("10:42:07") : std::string());
        return;
    }
    if (log == eventLines_) return;
    std::size_t dropped = eventLines_.size() + 1;   // not found
    for (std::size_t k = 0; k <= eventLines_.size(); ++k) {
        const std::size_t kept = eventLines_.size() - k;
        if (kept <= log.size() && std::equal(eventLines_.begin() + static_cast<std::ptrdiff_t>(k), eventLines_.end(),
                                             log.begin())) {
            dropped = k;
            break;
        }
    }
    const std::string now = clockNow();
    if (dropped > eventLines_.size()) {
        // A list that does not follow the last one (the server restarted).
        eventTimes_.assign(log.size(), now);
    } else {
        eventTimes_.erase(eventTimes_.begin(), eventTimes_.begin() + static_cast<std::ptrdiff_t>(dropped));
        eventTimes_.resize(log.size(), now);
    }
    eventLines_ = log;
}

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
    const Palette& pal = palette();
    const auto timeOf = [&](std::size_t i) {
        return i < eventTimes_.size() && eventLines_.size() == live.log.size() ? eventTimes_[i] : std::string();
    };
    const float lines = static_cast<float>(std::clamp<std::size_t>(live.log.size() + 1, 3, 9));
    const float height = lines * ImGui::GetTextLineHeightWithSpacing() + 2 * ImGui::GetStyle().WindowPadding.y;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    if (ImGui::BeginChild("events", ImVec2(0, height),
                          ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders)) {
        if (ImGui::BeginTable("##lines", 2, ImGuiTableFlags_SizingFixedFit)) {
            ImGui::TableSetupColumn("time", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("line", ImGuiTableColumnFlags_WidthStretch);
            for (std::size_t i = 0; i < live.log.size(); ++i) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const std::string t = timeOf(i);
                ImGui::TextDisabled("%s", t.empty() ? "" : t.c_str());
                ImGui::TableNextColumn();
                // What went wrong stands out in the list.
                wrapped(colour(eventIsError(live.log[i]) ? pal.danger : pal.text), capitalised(live.log[i]));
            }
            ImGui::EndTable();
        }
        // The newest line stays in view as lines arrive.
        if (live.log.size() != eventsShown_) ImGui::SetScrollHereY(1.0f);
        eventsShown_ = live.log.size();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    if (ImGui::SmallButton("Copy the events")) {
        std::string text;
        for (std::size_t i = 0; i < live.log.size(); ++i) {
            const std::string t = timeOf(i);
            text += (t.empty() ? std::string() : t + "  ") + live.log[i] + "\n";
        }
        ImGui::SetClipboardText(text.c_str());
    }
    tip("Copies these lines as text, with their times, to send with a question or a bug report.");
    if (live.haveStatus) {
        const AdtEngine::Status& st = live.status;
        std::string text = "Since Start: " + std::to_string(st.transfers) + " disk(s) copied, " +
                           std::to_string(st.requests) + " request(s) answered, " + std::to_string(st.dropped) +
                           " given up, " + std::to_string(st.bytesIn) + " byte(s) received, " +
                           std::to_string(st.bytesOut) + " sent.";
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
