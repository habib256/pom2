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

// Tools ▸ ADTPro Server — POM2's ADTPro server (AdtEngine.h) in one window,
// laid out in the order a person does things, for someone who has an Apple
// II and a cable and does not know ADTPro's words:
//
//   the bar at the top  always in view, whatever is scrolled: the state in
//                       words and colour, Start / Stop, the progress of a
//                       disk or of a file played, the input's level on the
//                       cassette, the error and what to do about it, the
//                       last event
//   1  Connection       the cable — serial, Ethernet (network) or cassette
//                       (audio cables) — which Apple II, and that cable's
//                       own few settings; the rest folded away
//   2  Disks on this    the folder the disks are kept in, with what it
//      computer         holds, and the two files served as drives (VSDrive);
//                       paths shown by their end, typed in on a click
//   3  On the Apple II  one task at a time, chosen by a row of buttons:
//                       start ADTPro with no disk (Speediboot on a serial
//                       cable, the Monitor's tape read on the cassette),
//                       copy a disk each way, use the drives — the first
//                       until the Apple II has spoken, then copying
//   Recent events       the server's own lines, copyable
//
// While the server runs, steps 1 and 2 shrink to what it uses, with a
// "Change the settings" that stops it after asking. A wide window puts
// steps 1-2 on the left and step 3 on the right, each scrolling alone.
//
// Every term of art is either in parentheses after plain words or behind a
// "(?)" tooltip. Sizes are multiples of the font size (the interface zoom),
// and below a width the labels go above their fields.
//
// Two Apple IIs can be served, and the window is there for both whatever the
// emulated machine has plugged in (owner, 2026-12-08):
//   * a REAL Apple II on this computer's serial port (AdtHost: AdtServer on
//     a thread of its own; nothing of the emulated machine is touched);
//   * the Apple II INSIDE POM2 (AdtMachineAccess, which MainWindow provides):
//     on one of its serial ports — a Super Serial Card or a //c port, the
//     server being that card's transport (AdtMachineTransport.h) — on an
//     Uthernet card (AdtGuestUdpBackend.h: a virtual host at 10.0.2.65, no
//     host socket) or on its cassette sockets (AdtCassetteLine.h).
// Each on any of the three cables the code supports: for the real one
// AdtHost::start / startUdp / startAudio (one server at a time, so the cable
// cannot change while it runs).
// One image, one writer (AdtServer.h): a volume POM2 already uses is refused
// at Start and a served volume is refused to every drive until its server
// stops — by the claim of the server that starts (AdtVolumeClaim.h, every
// server makes it). The window
// adds its own refusal, in words, before either is asked: Start is disabled
// while the OTHER Apple II's server holds one of the files chosen. While a
// server runs, step 2 shows what THAT server holds (AdtHost::config, or the
// card's AdtMachinePort), never the drafts typed for the other one.
//
// The window only presents and drives what AdtHost / AdtEngine offer. What
// it reads of a running server each frame goes through their own mutexes
// (AdtHost::state / lastError / log / status / udpStatus / audioStatus,
// AdtEngine::status), gathered once into a `Live` value; nothing else is
// shared with the server's thread. The sound devices are listed when the
// cassette cable is first shown and on Refresh, never every frame; the
// cassette's bootstrap files are read once, when their instructions are
// first drawn.

#ifndef POM2_ADTPRO_SERVER_IMGUI_H
#define POM2_ADTPRO_SERVER_IMGUI_H

#include "adtpro/AdtAutoStart.h"
#include "adtpro/AdtEngine.h"
#include "adtpro/AdtHost.h"

#include <functional>
#include "AudioCaptureDevice.h"
#include "SerialPort.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace pom2 {

class Settings;

/// One serial port of the EMULATED machine, as the window lists it.
struct AdtMachinePort {
    int                        slot = 0;
    bool                       builtIn = false;   ///< a //c port, not a card
    bool                       serving = false;   ///< the ADTPro server is its transport
    std::array<std::string, 2> volumes;           ///< while serving
    std::array<bool, 2>        readOnly{false, false};
    std::string                folder;            ///< while serving
};

/// An Ethernet card of the emulated machine.
struct AdtMachineNetCard {
    int         slot = 0;
    std::string name;      ///< "Uthernet II in slot 3"
};

/// The emulated machine's server on an Ethernet card or on the cassette
/// sockets, as the window shows it.
struct AdtMachineLink {
    bool                       present = false;   ///< the card is there / the machine has the sockets
    bool                       serving = false;
    AdtEngine::Status          status;            ///< while serving
    /// While serving: the files really served (the `.guest-…` copy once a
    /// write was diverted) and whether read-only IN EFFECT (asked for, or
    /// the file could not be opened for writing) — AdtEngine::vsDrivePath /
    /// vsDriveReadOnly, as the serial port's server reports them.
    std::array<std::string, 2> volumes;
    std::array<bool, 2>        readOnly{false, false};
    std::string                folder;
    // Cassette only (AdtCassetteLine::Status).
    uint64_t                   packetsIn = 0, packetsOut = 0, checksumErrors = 0;
    bool                       sending = false;   ///< a transmission waits for the Apple II or is being read
    bool                       sendingFile = false;   ///< …and it is a bootstrap file
    double                     sendSeconds = 0.0, sentSeconds = 0.0;   ///< its length, how much was read (machine time)
};

/// What the window needs of the emulated machine (MainWindow_AdtPro.cpp).
/// UI thread; never under the machine's lock (Start reads files).
class AdtMachineAccess
{
public:
    virtual ~AdtMachineAccess() = default;
    virtual std::vector<AdtMachinePort> ports() = 0;
    virtual bool start(int slot, const AdtEngine::Config& config, std::string& error) = 0;
    virtual void stop(int slot) = 0;
    /// The server on that port, valid for this frame; null when none.
    virtual AdtEngine* engine(int slot) = 0;
    /// Open Slot Configuration (to plug a Super Serial Card, an Uthernet).
    virtual void openSlotConfig() = 0;

    // Ethernet: the server takes the card's transport's place and wraps it.
    virtual std::vector<AdtMachineNetCard> networkCards() = 0;
    virtual AdtMachineLink ethernet(int slot) = 0;
    virtual bool startEthernet(int slot, const AdtEngine::Config& config, std::string& error) = 0;
    virtual void stopEthernet(int slot) = 0;

    // Cassette: the server takes the recorder's place on the two sockets.
    virtual bool hasCassette() = 0;            ///< false on a //c-class machine
    virtual AdtMachineLink cassette() = 0;
    virtual bool startCassette(const AdtEngine::Config& config, std::string& error) = 0;
    virtual void stopCassette() = 0;
    /// Play a bootstrap file to the Apple II (AdtCassetteLine::sendFile).
    virtual bool playCassette(const std::vector<uint8_t>& bytes, std::string& error) = 0;
    /// Give up the file being played (AdtCassetteLine::cancelSend).
    virtual void cancelCassette() {}
    /// For a REAL Apple II on the cassette cable: called (on the server's
    /// thread) with true while POM2 plays a transmission, false after — to
    /// keep the emulated machine's own sound out of the same output
    /// (AdtAudioLink::Config::onPlaying). Empty: nothing is muted.
    virtual std::function<void(bool)> emulatorSoundHook() { return {}; }
    /// Show a folder of this computer in its file manager (the disk folder's
    /// "Open folder"). By default ImGui's shell opener; MainWindow's waits
    /// for nothing on Linux (openHostPathDetached).
    virtual void openFolder(const std::string& path);
    /// A disk has just been copied: ask the system for the user's attention
    /// (the Dock icon bounces, the taskbar button flashes) when POM2 is not
    /// in front. Nothing by default.
    virtual void requestAttention() {}
    /// Type keys on the emulated Apple II's keyboard, control characters
    /// included ("\r" is Return): the lines step 3 shows. False when none
    /// could be queued.
    virtual bool typeKeys(const std::string& keys) { (void)keys; return false; }
    /// Keys typed and not yet read by the emulated Apple II.
    virtual std::size_t keysPending() { return 0; }
    /// Drop the keys typed and not yet read (the one button cancelled).
    virtual void clearKeys() {}
    /// The emulated machine's own time, in seconds (its crystal: the speed
    /// menu does not change what a second of it is); < 0 when unknown.
    virtual double machineSeconds() { return -1.0; }
};

class AdtProServerPanel
{
public:
    /// Reads `adtpro_*` from the settings (absent keys: a real Apple II on a
    /// serial cable, 115200 baud, Speediboot at 9600, no handshake, POM2's
    /// ADTPro folder; with no port saved, the first one this computer lists;
    /// Ethernet for this computer only on port 6502; the system's sound
    /// devices at volume 0.8).
    explicit AdtProServerPanel(const Settings& settings);

    /// Draw the window. `settings` is written when a Start is ACCEPTED —
    /// the volumes claimed, the emulated card's transport in place — unless
    /// `readOnly` (a kiosk session writes no setting). For the real Apple II
    /// the port is opened a moment later, on the server's thread: a port
    /// that then fails to open has been saved all the same (it is the one
    /// the user chose, and the error names it).
    void render(bool& open, Settings& settings, bool readOnly, AdtMachineAccess& machine);

    /// A file dropped on POM2's window (MainWindow::routeAdtProDrop): whether
    /// this window takes it — shown, and under the drop point (`atPointer`,
    /// window coordinates), as of the last frame drawn. Never a file that
    /// comes with no point (a Finder double-click, the Dock): that one is
    /// opened, whatever window is in front.
    bool takesDrop(bool atPointer, float x, float y) const;
    /// A disk image dropped on the window. A .po / .hdv / .2mg volume while
    /// no server runs (the fields would change under it): the first free
    /// drive, else drive 1. Any other disk image, or a volume while a server
    /// runs: copied into the disk folder (never over a file there; a second
    /// name instead), where the Apple II can be sent it. True when taken;
    /// what happened is said in step 2.
    bool offerVolume(const std::string& path);
    /// A file dropped on the window that it did not take: said in step 2
    /// for a while (the drop itself is swallowed by the caller — a disk
    /// aimed at this window is never inserted and booted instead).
    void noteDropRefused(const std::string& path);
    /// Something that happened to an emulated machine's server while no
    /// window looked (its restart at launch failed): shown in the events
    /// and as the state in the bar at the top. UI thread; kept until a window shows it.
    /// `error` false: only a line of the events (the window closing stopped
    /// the cassette server — nothing went wrong).
    static void postMachineNotice(const std::string& text, bool error = true);
    /// The window was closed: the REAL Apple II's server, which nobody can
    /// see any more, is stopped whatever its cable (the emulated machine's
    /// stay: they belong to the machine), the one button's sequence too,
    /// and no drop.
    void stop();
    /// Each frame the window is not drawn (a hidden dock tab is drawn as
    /// render; KIOSK draws no panel): what follows a server — the one
    /// button's sequence, the events, a disk copied — goes on.
    void background(Settings& settings, bool readOnly, AdtMachineAccess& machine);

    /// The code of a speed in the serial firmware's Ctrl-A command
    /// (Ctrl-A <code>B); -1 when it has none. [B] ADTPro bootstrap.apt:73
    /// @ v_2_1_0: "<ctrl-A>14B" for its 9600 default. [B] Super Serial Card
    /// Installation and Operating Manual (Apple, 1981) p. 15, Table 2-5
    /// (OCR; page image checked 2026-12-10): 0 = the switches, 1 = 50, 2 =
    /// 75, 3 = 110, 4 = 135, 5 = 150, 6 = 300, 7 = 600, 8 = 1200, 9 = 1800,
    /// 10 = 2400, 11 = 3600, 12 = 4800, 13 = 7200, 14 = 9600, 15 = 19200 —
    /// the 6551's control-register table ([B] Rockwell R6551 data sheet,
    /// bits 0-3). [F] the //c's table: the IIc TRM's is garbled in the OCR;
    /// its $047C = $16 "300 baud" screen hole agrees on 6 = 300. Settled by:
    /// that page's image.
    static int sscBaudCode(int baud);

    /// For the screenshot probe (tests/adtpro_server_ui_probe.cpp) alone: a
    /// server's state to DRAW in place of the real one's, so that "waiting",
    /// "transferring" and "error" can be looked at with no serial port
    /// opened. Nothing starts; POM2 never sets one.
    struct Preview {
        AdtHost::State                state = AdtHost::State::Idle;
        std::string                   error;
        AdtEngine::Status             status;
        std::vector<std::string>      log;
        bool                          replacePorts = false;   ///< draw `ports` as the host's list
        std::vector<SerialPort::Info> ports;
        AdtUdpLink::Status            udp;                    ///< the Ethernet cable's
        AdtAudioLink::Status          audio;                  ///< the cassette cable's
        bool                          replaceSound = false;   ///< draw these as the host's devices
        std::vector<AudioEndpoint>    inputs, outputs;
        std::string                   playTitle;              ///< the bootstrap file being played
        double                        playTotal = 0.0;        ///< its length, seconds
        /// This computer's addresses as the Ethernet status shows them
        /// (HostAddresses.h): on a local network, and self-assigned.
        std::vector<std::string>      lanAddresses, directAddresses;
        bool                          openFolds = false;      ///< every fold of the window open
        int                           task = -1;              ///< step 3's task shown (-1: as a user would see it)
        double                        secondsLeft = -1.0;     ///< the transfer's estimate (-1: none yet)
        std::string                   copiedNote;             ///< "a disk was just copied", as the bar says it
    };
    void setPreview(const Preview& preview);

private:
    enum class Target { Real, Machine };
    enum class Cable { Serial, Ethernet, Cassette };

    /// What the chosen server says this frame, read once (the file comment).
    struct Live {
        AdtHost::State           state = AdtHost::State::Idle;
        std::string              error;
        AdtEngine::Status        status;
        bool                     haveStatus = false;
        std::vector<std::string> log;
        AdtUdpLink::Status       udp;      ///< a real Apple II on Ethernet
        AdtAudioLink::Status     audio;    ///< a real Apple II on the cassette
        AdtMachineLink           link;     ///< the emulated one on Ethernet or the cassette
        bool busy() const { return state == AdtHost::State::Serving; }
    };
    /// A cassette bootstrap file, read once (AdtAudioBootstrap.h).
    struct BootFile {
        bool             tried = false, ok = false;
        AdtAudioBootFile file;
        double           seconds = 0.0;    ///< its tape's length (computed once: it encodes the file)
        std::string      error;
    };
    /// A file another running server holds, and whose server (Start's refusal).
    struct Held { std::string path, who; };
    /// What the window says about the folder and the two files (step 2).
    struct DiskFacts {
        std::string              key;             ///< the three paths it was read for
        bool                     folderExists = false;
        bool                     truncated = false;   ///< the scan stopped at its bound
        std::size_t              images = 0;
        /// The first few disk images, sorted, with their sizes in bytes.
        std::vector<std::pair<std::string, unsigned long long>> listed;
        std::array<bool, 2>      volumeMissing{false, false};
        /// Why that file cannot be a drive of the Apple II ("" = it can):
        /// VsDriveProtocol::volumeProblem — a DOS-order or nibble image, a
        /// size that is not whole blocks, a damaged 2IMG.
        std::array<std::string, 2> volumeProblem;
        std::array<bool, 2>      volumeLocked{false, false};   ///< write-protected on this computer
    };

    void refreshPorts();
    void refreshDiskFacts(bool force);
    Live gather(AdtMachineAccess& machine, const AdtMachinePort* port);
    /// What every frame does, window drawn or not: gather the server shown,
    /// what the others hold, step 2's facts, and follow the events, the
    /// transfer and the one button's sequence.
    Live prepare(Settings& settings, bool readOnly, AdtMachineAccess& machine,
                 const std::vector<AdtMachinePort>& ports);
    /// Stop the one button's sequence and what it left: the file queued on
    /// the cassette line, the keys not yet typed. `why` "" for the user's
    /// Cancel.
    void stopAutoStart(AdtMachineAccess& machine, const std::string& why);
    void refreshSound();
    const BootFile& bootFile(AdtAudioBoot which);
    static AdtHost::Transport transportOf(Cable cable);
    std::string whyNotReady(AdtMachineAccess& machine, const AdtMachinePort* port) const;
    /// whyNotReady's parts: a file another server holds, step 1, step 2 —
    /// for the check marks on the steps' titles.
    std::string heldProblem() const;
    std::string connectionProblem(AdtMachineAccess& machine, const AdtMachinePort* port) const;
    std::string disksProblem() const;
    /// Copy a dropped disk image into the disk folder (offerVolume).
    bool copyIntoFolder(const std::string& path);
    /// Say what became of a file dropped (step 2, for half a minute).
    void noteDrop(const std::string& text, bool ok);
    /// The events' times (when each line was first seen) and the transfer's
    /// rate, followed once a frame (render).
    void followEvents(const std::vector<std::string>& log, const std::string& key);
    void followTransfer(AdtMachineAccess& machine, const Live& live, const std::string& key);
    void drawStatusBar(Settings& settings, bool readOnly, AdtMachineAccess& machine,
                       const AdtMachinePort* port, const Live& live);
    void drawCableBar(AdtMachineAccess& machine, const Live& live);
    void drawSetup(AdtMachineAccess& machine, const std::vector<AdtMachinePort>& ports,
                   const AdtMachinePort* port, const Live& live);
    void drawTarget();
    void drawSummary(AdtMachineAccess& machine, const std::vector<AdtMachinePort>& ports,
                     const AdtMachinePort* port, const Live& live);
    void drawCableHelp(const Live& live);
    bool pathField(int which, const char* id, std::string& path, float trailing, const char* empty);
    void drawFolderContents(AdtMachineAccess& machine, const std::string& folder);
    void drawNotifyOption();
    /// Step 3 for the Apple II inside POM2: one button that starts the
    /// server if needed, types the keys and sends ADTPro (AdtAutoStart).
    void drawAutoStart(AdtMachineAccess& machine, const AdtMachinePort* port, const Live& live);
    void followAutoStart(AdtMachineAccess& machine, const AdtMachinePort* port);
    void drawConnection(AdtMachineAccess& machine, const std::vector<AdtMachinePort>& ports, bool busy);
    void drawRealPort();
    void drawRealEthernet();
    void drawRealCassette();
    void drawMachineCable(AdtMachineAccess& machine, const std::vector<AdtMachinePort>& ports);
    void drawDisks(AdtMachineAccess& machine);
    bool startServer(AdtMachineAccess& machine, const AdtMachinePort* port);
    void stopServer(AdtMachineAccess& machine, const AdtMachinePort* port);
    void saveChoices(Settings& settings, const AdtMachinePort* port) const;
    void drawOnTheApple(AdtMachineAccess& machine, const AdtMachinePort* port, const Live& live);
    void drawSpeediboot(AdtMachineAccess& machine, const AdtMachinePort* port, bool serving);
    void drawTapeBoot(AdtMachineAccess& machine, const Live& live);
    void drawCopySteps(const AdtMachinePort* port, bool toComputer);
    void drawDriveSteps(bool serving);
    void drawEvents(const Live& live);
    AdtEngine::Config engineConfig();
    const AdtMachinePort* chosenPort(const std::vector<AdtMachinePort>& ports) const;
    int  appleSlot(const AdtMachinePort* port) const;
    bool appleIsIIc(const AdtMachinePort* port) const;

    AdtHost                        host_;
    std::vector<SerialPort::Info>  ports_;
    Target                         target_ = Target::Real;
    Cable                          cable_ = Cable::Serial;
    // Ethernet, a real Apple II: who may call, and on which port.
    bool                           udpLan_ = false;
    /// "Who may connect" has been chosen (now, or in an earlier session:
    /// the setting exists). Until then nothing is preselected and Start is
    /// held back — AdtProServerPanel::drawRealEthernet says why.
    bool                           udpReachChosen_ = false;
    std::vector<std::string>       lanAddresses_;       ///< this computer's (HostAddresses.h), read once a second
    std::vector<std::string>       directAddresses_;    ///< its 169.254 ones: a cable straight to the Apple II
    double                         lanAddressesAt_ = -10.0;
    int                            udpPort_ = 6502;
    int                            machineNetSlot_ = 3;
    // Cassette, a real Apple II: this computer's sound devices ("" = the
    // system's default) and how loud POM2 plays.
    std::string                    soundIn_, soundOut_;
    float                          soundVolume_ = 0.8f;
    std::vector<AudioEndpoint>     inputs_, outputs_;
    std::string                    soundListError_;
    bool                           soundListed_ = false;
    std::array<BootFile, 4>        bootFiles_;
    int                            tapeClient_ = 0;      ///< which ADTPro the tape sends: 0 cassette, 1 serial, 2 Ethernet
    std::string                    playTitle_;         ///< the bootstrap file sent last
    double                         playTotal_ = 0.0;
    std::string                    playError_;
    bool                           playSeen_ = false;  ///< that file was seen playing (its line goes when it ends)
    bool                           machineServing_ = false;   ///< any server of the emulated machine, this frame
    std::vector<Held>              held_;              ///< what the OTHER running servers hold, this frame
    std::string                    port_;
    int                            baud_ = SerialPort::kDefaultBaud;
    int                            bootBaud_ = 9600;
    bool                           handshake_ = false;
    int                            machineSlot_ = 2;
    int                            realSlot_ = 2;      ///< the real Apple's card slot, for the instructions
    bool                           realIIc_ = false;   ///< the real Apple is a //c (or IIgs)
    std::string                    folder_;
    std::array<std::string, 2>     volume_;
    std::array<bool, 2>            readOnly_{false, false};
    std::shared_ptr<const AdtBootstrapFiles> bootstrap_;
    std::string                    bootstrapError_;
    std::string                    machineError_;      ///< the last emulated Start's refusal
    /// The emulated machine's server was seen serving / Stop was pressed:
    /// a server that goes away WITHOUT a Stop (slot configuration, another
    /// Apple II model, a session loaded) is said in the events (gather).
    bool                           machineSeenServing_ = false;
    bool                           machineStopAsked_ = false;
    std::string                    machineSeenKey_;    ///< target, cable and slot that was for
    uint64_t                       machineNotices_ = 0;   ///< AdtEngine::Status::notices already listed
    std::string                    dropNote_;          ///< why the last file dropped here was not taken
    double                         dropNoteAt_ = 0.0;
    std::string                    speedibootError_;
    std::unique_ptr<Preview>       preview_;           ///< the probe's (setPreview)
    DiskFacts                      facts_;
    bool                           pathEdited_ = false;   ///< a path field has the keyboard
    uint64_t                       factsTransfers_ = 0;   ///< disks moved when facts_ was read
    AdtHost::State                 lastState_ = AdtHost::State::Idle;
    std::vector<std::string>       machineLog_;        ///< the emulated server's activity, as seen
    std::string                    machineActivity_;
    std::size_t                    eventsShown_ = 0;   ///< lines drawn last frame (scroll to new)
    bool                           shown_   = false;
    bool                           anyServing_ = false;   ///< either Apple II's server, last frame
    // What step 2 shows: the running server's own, else the drafts below.
    std::string                    shownFolder_;
    std::array<std::string, 2>     shownVolume_;
    std::array<bool, 2>            shownReadOnly_{false, false};
    float                          x0_ = 0, y0_ = 0, x1_ = 0, y1_ = 0;
    // Step 3's task: 0 start ADTPro, 1 copy to this computer, 2 copy to the
    // Apple II, 3 drives. Until a button is pressed it follows the server
    // (the start until the Apple II has asked for something).
    int                            task_ = 0;
    bool                           taskChosen_ = false;
    // pathField: which path (folder, drive 1, drive 2) is being typed, and
    // which one takes the keyboard on the next frame.
    std::array<bool, 3>            pathEditing_{false, false, false};
    int                            pathFocus_ = -1;
    // The drop note is good news (a disk copied into the folder) or not.
    bool                           dropNoteOk_ = false;
    // A disk name copied from the folder's list, said for a moment.
    std::string                    copiedName_;
    double                         copiedNameAt_ = -100.0;
    // Recent events' times: one per line of the log, "" when not seen arrive.
    std::vector<std::string>       eventLines_;
    std::vector<std::string>       eventTimes_;
    std::string                    eventKey_;
    // The transfer under way: where it started (time, units done), for the
    // time left; and the disks copied, to say when one more is.
    std::string                    transferKey_;
    double                         transferT0_ = 0.0;
    unsigned                       transferDone0_ = 0;
    double                         secondsLeft_ = -1.0;
    std::string                    countKey_;
    uint64_t                       countSeen_ = 0;
    std::string                    copiedNote_;        ///< "GAMES.DSK copied", for a while
    double                         copiedNoteAt_ = -100.0;
    bool                           notify_ = true;     ///< setting adtpro_notify
    AdtAutoStart                   autoStart_;         ///< the one button's sequence, for the Apple II in POM2
    std::string                    autoStartKey_;      ///< target, cable and slot it runs for
    int                            shownFrame_ = -10;  ///< ImGui frame the window was last drawn in
    void*                          rootWindow_ = nullptr;   ///< its root window (ImGuiWindow*), for takesDrop
    std::string                    machineErrorKey_;   ///< cable and slot the emulated server's error is for
    double                         factsAt_ = -100.0;  ///< when step 2's facts were last read
    Settings*                      settingsNow_ = nullptr;   ///< render's, while it draws
    bool                           readOnlyNow_ = false;
};

} // namespace pom2

#endif // POM2_ADTPRO_SERVER_IMGUI_H
