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

// Tools ▸ ADTPro Server: the window of POM2's ADTPro server
// (adtpro/AdtProServer_ImGui.h, docs/adt_server_plan.md). Built on first
// use; the REAL Apple II's server is the window's own and stops when the
// window closes. The emulated machine's servers are this file's business
// (AdtMachineAccess), one per cable:
//
//   serial     the server is a serial card's transport, started through the
//              device panels' coordinator, which re-resolves the card under
//              the machine lock and starts the transport off it;
//   Ethernet   an AdtGuestUdpBackend put on an Uthernet card in place of its
//              transport (which it wraps): the CARD owns it. It is found
//              again through the card every time (never a pointer kept
//              here), opened and closed with the lock released, swapped in
//              and out under it;
//   cassette   an AdtCassetteLine plugged into the deck's jacks
//              (CassetteDevice::setLine, non-owning): MainWindow owns it,
//              in `adtMachineLinks_`.
//
// The last two hold files (the VSDrive volumes, claimed) and are pointed at
// by the machine, so they are stopped before the machine is replaced:
// `stopAdtMachineLinks`, called by stopSlotNetworkWorkers (a profile switch,
// a slot rebuild) and by ~MainWindow; a session load stops them itself
// (SessionMachine.cpp `stopOutgoingHostWorkers`, which has no MainWindow),
// and `tidyAdtMachineLinks`, run every frame, then lets go of what it finds
// stopped. A volume dropped ON the window fills a VSDrive field
// (routeAdtProDrop, called from onFileDrop in MainWindow_FileInput.cpp).

#include "MainWindow.h"

#include "AudioDevice.h"
#include "CpuClock.h"

#include "DevicePanelCoordinator.h"
#include "EmulationController.h"
#include "Logger.h"
#include "NetworkBackend.h"
#include "NetworkCardSettings.h"
#include "SlotBus.h"
#include "SuperSerialCard.h"
#include "SystemProfile.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "UnsavedMediaNotice_ImGui.h"
#include "adtpro/AdtAudioCodec.h"
#include "adtpro/AdtCassetteLine.h"
#include "adtpro/AdtGuestUdpBackend.h"
#include "adtpro/AdtProServer_ImGui.h"

#include <GLFW/glfw3.h>

#include <atomic>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace pom2 {

/// The emulated machine's ADTPro servers that are not a serial card's
/// transport (the file comment). UI thread only.
struct AdtMachineLinks {
    std::unique_ptr<AdtCassetteLine> cassette;        ///< plugged into the deck while set
    AdtEngine::Config                cassetteConfig;
    std::map<int, AdtEngine::Config> ethernet;        ///< by slot: what each card's server was given
};

} // namespace pom2

namespace {

// The Ethernet card in `slot` and the server on it, if any. `bus` is read on
// the UI thread (topology) or under the lock, as the caller says.
using pom2::NetworkBackend;
using pom2::UthernetCard;
using pom2::UthernetIICard;

struct NetCard {
    UthernetCard*   one = nullptr;
    UthernetIICard* two = nullptr;
    explicit operator bool() const { return one || two; }
    NetworkBackend* backend() const { return one ? one->backend() : two ? two->backend() : nullptr; }
    pom2::AdtGuestUdpBackend* server() const { return dynamic_cast<pom2::AdtGuestUdpBackend*>(backend()); }
    void setBackend(std::unique_ptr<NetworkBackend> b) const
    {
        if (one) one->setBackend(std::move(b));
        else if (two) two->setBackend(std::move(b));
    }
};

NetCard netCardIn(SlotBus& bus, int slot)
{
    NetCard c;
    if (slot < 1 || slot >= SlotBus::kSlotCount) return c;
    c.one = dynamic_cast<UthernetCard*>(bus.peripheral(slot));
    if (!c.one) c.two = dynamic_cast<UthernetIICard*>(bus.peripheral(slot));
    return c;
}

// Stop the server on the Ethernet card in `slot`: closed with the lock
// released (it commits the volumes' last writes), then the transport it
// wrapped goes back on the card under the lock.
void stopEthernetLink(EmulationController& controller, int slot)
{
    pom2::AdtGuestUdpBackend* server = netCardIn(controller.memory().slotBus(), slot).server();
    if (!server) return;
    server->close();
    auto st = controller.lockState();
    const NetCard card = netCardIn(st.memory().slotBus(), slot);
    if (pom2::AdtGuestUdpBackend* still = card.server()) card.setBackend(still->releaseInner());
}

// Unplug the cassette server: out of the deck under the lock, then closed
// and destroyed with the lock released.
void stopCassetteLink(EmulationController& controller, pom2::AdtMachineLinks& links)
{
    if (!links.cassette) return;
    {
        auto st = controller.lockState();
        if (controller.cassette().line() == links.cassette.get()) controller.cassette().setLine(nullptr);
    }
    links.cassette->close();
    links.cassette.reset();
}

class MachineAccess final : public pom2::AdtMachineAccess
{
public:
    MachineAccess(EmulationController& controller, pom2::DevicePanelCoordinator& coordinator,
                  const pom2::Settings& settings, pom2::AdtMachineLinks& links, bool cassetteJacks,
                  bool& slotConfigShown, GLFWwindow* window)
        : controller_(controller), coordinator_(coordinator), settings_(settings), links_(links),
          cassetteJacks_(cassetteJacks), slotConfigShown_(slotConfigShown), window_(window) {}

    std::vector<pom2::AdtMachinePort> ports() override
    {
        std::vector<pom2::AdtMachinePort> out;
        for (const auto& s : coordinator_.captureSerialCards()) {
            pom2::AdtMachinePort p;
            p.slot = s.slot;
            p.builtIn = s.builtInPort;
            p.serving = s.vsDriveActive;
            p.volumes = s.vsDrivePaths;
            p.readOnly = s.vsDriveReadOnly;
            p.folder = s.adtFolder;
            out.push_back(std::move(p));
        }
        return out;
    }

    bool start(int slot, const pom2::AdtEngine::Config& config, std::string& error) override
    {
        pom2::DevicePanelCoordinator::SerialCommand cmd;
        cmd.slot = slot;
        cmd.requestStartVsDrive = true;
        cmd.vsDrivePaths = config.volumes;
        cmd.vsDriveReadOnly = config.readOnly;
        cmd.adtFolder = config.folder;
        cmd.adtBootstrap = config.bootstrap;
        const auto r = coordinator_.applySerial(cmd);
        if (!r.cardFound) { error = "That serial port is gone (the machine changed)."; return false; }
        if (!r.startSucceeded) { error = r.error.empty() ? "The server did not start." : r.error; return false; }
        return true;
    }

    void stop(int slot) override
    {
        pom2::DevicePanelCoordinator::SerialCommand cmd;
        cmd.slot = slot;
        cmd.requestStopVsDrive = true;
        coordinator_.applySerial(cmd);
    }

    pom2::AdtEngine* engine(int slot) override
    {
        // SlotBus topology is UI-thread-confined (CLAUDE.md, "Reach the
        // emulated state through the lock"), and the transport is written by
        // the UI thread alone; the engine's own mutex guards what it returns.
        auto* card = dynamic_cast<SuperSerialCard*>(controller_.memory().slotBus().peripheral(slot));
        return card ? card->adtEngine() : nullptr;
    }

    void openSlotConfig() override { slotConfigShown_ = true; }

    // ── Ethernet ────────────────────────────────────────────────────────

    std::vector<pom2::AdtMachineNetCard> networkCards() override
    {
        std::vector<pom2::AdtMachineNetCard> out;
        SlotBus& bus = controller_.memory().slotBus();   // UI thread: topology
        for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
            const NetCard card = netCardIn(bus, slot);
            if (!card) continue;
            out.push_back({slot, std::string(card.one ? "Uthernet" : "Uthernet II") + " in slot " +
                                     std::to_string(slot)});
        }
        return out;
    }

    pom2::AdtMachineLink ethernet(int slot) override
    {
        pom2::AdtMachineLink l;
        const NetCard card = netCardIn(controller_.memory().slotBus(), slot);
        l.present = static_cast<bool>(card);
        pom2::AdtGuestUdpBackend* server = card.server();
        if (!server || !server->engine().isOpen()) return l;
        l.serving = true;
        l.status = server->engine().status();          // its own mutex
        const auto it = links_.ethernet.find(slot);
        if (it != links_.ethernet.end()) l.folder = it->second.folder;
        // What is really served, not what was asked for at Start.
        for (std::size_t d = 0; d < 2; ++d) {
            l.volumes[d] = server->vsDrivePath(d);
            l.readOnly[d] = server->vsDriveReadOnly(d);
        }
        return l;
    }

    bool startEthernet(int slot, const pom2::AdtEngine::Config& config, std::string& error) override
    {
        const NetCard seen = netCardIn(controller_.memory().slotBus(), slot);
        if (!seen) { error = "That network card is gone (the machine changed)."; return false; }
        if (seen.server()) stopEthernetLink(controller_, slot);
        // Built and opened with the lock released: the volumes are read and
        // claimed here. The card's own transport is made again from the
        // settings, as Slot Configuration made it, and wrapped.
        // Beam cycles at the crystal's rate: an accelerator turned on or off
        // after the Start skewed the engine's timeouts by its multiplier when
        // CPU cycles were divided by the clock frozen at Start (bug hunt
        // 2026-12-09). The backend is polled on the CPU thread, lock held.
        EmulationController* c = &controller_;
        auto net = std::make_unique<pom2::AdtGuestUdpBackend>(
            pom2::makeEthernetBackend(settings_, "ADTPro"),
            [c] { return c->memory().videoNow(); }, crystalHz());
        if (!net->open(config, error)) return false;
        bool placed = false;
        {
            auto st = controller_.lockState();
            const NetCard card = netCardIn(st.memory().slotBus(), slot);
            if (card) { card.setBackend(std::move(net)); placed = true; }
        }
        if (!placed) {
            net->close();
            error = "That network card is gone (the machine changed).";
            return false;
        }
        links_.ethernet[slot] = config;
        return true;
    }

    void stopEthernet(int slot) override
    {
        stopEthernetLink(controller_, slot);
        links_.ethernet.erase(slot);
    }

    // ── Cassette ────────────────────────────────────────────────────────

    bool hasCassette() override { return cassetteJacks_; }

    pom2::AdtMachineLink cassette() override
    {
        pom2::AdtMachineLink l;
        l.present = cassetteJacks_;
        if (!links_.cassette) return l;
        l.serving = true;
        l.status = links_.cassette->engine().status();
        const pom2::AdtCassetteLine::Status s = links_.cassette->status();
        l.packetsIn = s.packetsIn;
        l.packetsOut = s.packetsOut;
        l.checksumErrors = s.checksumErrors;
        l.sending = s.sending;
        l.sendingFile = s.file;
        l.sendSeconds = s.sendSeconds;
        l.sentSeconds = s.sentSeconds;
        l.folder = links_.cassetteConfig.folder;
        for (std::size_t d = 0; d < 2; ++d) {
            l.volumes[d] = links_.cassette->vsDrivePath(d);
            l.readOnly[d] = links_.cassette->vsDriveReadOnly(d);
        }
        return l;
    }

    bool startCassette(const pom2::AdtEngine::Config& config, std::string& error) override
    {
        if (!cassetteJacks_) { error = "This Apple II has no cassette sockets."; return false; }
        stopCassetteLink(controller_, links_);
        // The deck stamps $C020/$C060 in BEAM cycles (CassetteLine.h): the
        // crystal's clock, never the accelerated CPU's — under a Zip Chip
        // at x4 every leader half-cycle read as a quarter of its length and
        // the server heard nothing (bug hunt 2026-12-09).
        auto line = std::make_unique<pom2::AdtCassetteLine>(crystalHz());
        if (!line->open(config, error)) return false;     // lock released: reads the volumes
        {
            auto st = controller_.lockState();
            controller_.cassette().setLine(line.get());
        }
        links_.cassette = std::move(line);
        links_.cassetteConfig = config;
        return true;
    }

    void stopCassette() override { stopCassetteLink(controller_, links_); }

    bool playCassette(const std::vector<uint8_t>& bytes, std::string& error) override
    {
        if (!links_.cassette) { error = "Start the server first."; return false; }
        if (!links_.cassette->sendFile(bytes, pom2::adtaudio::kBootstrapLeaderCycles)) {
            error = "Something is already being played to the Apple II: wait for it to end.";
            return false;
        }
        return true;
    }

    std::function<void(bool)> emulatorSoundHook() override
    {
        // The output held, not the user's mute: `master_muted` is a
        // setting, saved at quit and by every autosave, and a tape playing
        // at that moment would have left the next launch silent
        // (AudioDevice::setOutputHeld). The audio device outlives the
        // server's thread (MainWindow destroys the panel, and with it the
        // server, before the controller); the flag is atomic.
        AudioDevice* device = &controller_.audio();
        return [device](bool playing) { device->setOutputHeld(playing); };
    }

    void cancelCassette() override
    {
        if (links_.cassette) links_.cassette->cancelSend();
    }

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    // ImGui's opener waits for xdg-open, which may keep a file manager in
    // the foreground: the detached one (MainWindow_Chrome.cpp).
    void openFolder(const std::string& path) override { (void)pom2::openHostPathDetached(path); }
#endif

    // The raw paste: the clipboard paste drops control keys by design, and
    // Ctrl-A IS the command here. The paste FIFO has its own lock.
    bool typeKeys(const std::string& keys) override
    {
        return !keys.empty() && controller_.memory().pasteRawKeys(keys.data(), keys.size()) > 0;
    }

    std::size_t keysPending() override { return controller_.memory().pendingPasteSize(); }
    void clearKeys() override { controller_.memory().cancelPaste(); }

    // The crystal's time (Memory::videoNow), read under the machine's lock.
    /// The crystal's clock: beam cycles a second, accelerator or not.
    double crystalHz()
    {
        auto st = controller_.lockState();
        return static_cast<double>(pom2VideoTiming(st.memory().videoStandard()).cpuClockHz);
    }

    double machineSeconds() override
    {
        auto st = controller_.lockState();
        const double hz = static_cast<double>(pom2VideoTiming(st.memory().videoStandard()).cpuClockHz);
        return hz > 0.0 ? static_cast<double>(st.memory().videoNow()) / hz : -1.0;
    }

    // A disk copied while the user is elsewhere: the Dock icon bounces, the
    // taskbar button flashes (GLFW; nothing when POM2 is in front, and the
    // browser has no such request).
    void requestAttention() override
    {
#ifndef __EMSCRIPTEN__
        if (window_ && !glfwGetWindowAttrib(window_, GLFW_FOCUSED)) glfwRequestWindowAttention(window_);
#endif
    }

private:
    EmulationController&          controller_;
    pom2::DevicePanelCoordinator& coordinator_;
    const pom2::Settings&         settings_;
    pom2::AdtMachineLinks&        links_;
    bool                          cassetteJacks_;
    bool&                         slotConfigShown_;
    GLFWwindow*                   window_;
};

} // namespace

void MainWindow::stopAdtMachineLinks()
{
    // Never throws: stopSlotNetworkWorkers and the destructor call it, and
    // neither has a catch above it.
    if (!adtMachineLinks_ || !controller) return;
    try {
        for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) stopEthernetLink(*controller, slot);
        adtMachineLinks_->ethernet.clear();
        stopCassetteLink(*controller, *adtMachineLinks_);
    } catch (const std::exception& e) {
        pom2::log().warn("ADTPro", std::string("stopping the emulated machine's server failed: ") + e.what());
    } catch (...) {
        pom2::log().warn("ADTPro", "stopping the emulated machine's server failed");
    }
}

// What a session load stopped behind this file's back (SessionMachine.cpp
// closes the servers and unplugs the cassette line; it cannot destroy what
// MainWindow owns): let go of it. Every frame, cheap: pointer reads.
static void tidyAdtMachineLinks(EmulationController& controller, pom2::AdtMachineLinks& links)
{
    if (links.cassette && controller.cassette().line() != links.cassette.get())
        stopCassetteLink(controller, links);
    for (auto it = links.ethernet.begin(); it != links.ethernet.end();) {
        pom2::AdtGuestUdpBackend* server = netCardIn(controller.memory().slotBus(), it->first).server();
        if (server && server->engine().isOpen()) { ++it; continue; }
        if (server) stopEthernetLink(controller, it->first);   // closed: its transport back on the card
        it = links.ethernet.erase(it);
    }
}

void MainWindow::renderAdtProServerWindow()
{
    if (controller && adtMachineLinks_) tidyAdtMachineLinks(*controller, *adtMachineLinks_);
    // Drawn every frame (the registry's `always`): the frame the window is
    // closed, the real Apple II's server stops — a port served from a window
    // nobody can see would go on writing into the volumes. The emulated
    // machine's servers belong to the machine and stay (the serial one is
    // shown in the card's panel too; the window stops them).
    //
    // KIOSK (F10, Ctrl+Alt+F): this function is not called there — no panel
    // is drawn — so a server already running goes on, the real Apple II's
    // included: kiosk is windowing only, and a 20-minute transfer must not
    // die because the user went full screen. It writes no setting while it
    // runs (the choices are saved at a Start click, never by the server),
    // so a kiosk-launched session's read-only promise holds.
    bool& open = show(pom2::PanelId::AdtProServer);
    if (!open) {
        if (adtProServer_) adtProServer_->stop();
        // The cassette sockets too: while that server is plugged the
        // cassette recorder of the emulated machine is out of the circuit
        // (CassetteLine.h), and with the window closed nothing on screen
        // said why LOAD and SAVE had stopped working.
        if (controller && adtMachineLinks_ && adtMachineLinks_->cassette) {
            stopCassetteLink(*controller, *adtMachineLinks_);
            pom2::AdtProServerPanel::postMachineNotice(
                "The server on the cassette sockets was stopped when this window was closed: the "
                "cassette recorder of the Apple II in POM2 works again.",
                /*error=*/false);
        }
        return;
    }
    if (!controller || !devicePanelCoordinator_) return;
    if (!adtProServer_) adtProServer_ = std::make_unique<pom2::AdtProServerPanel>(*settings);
    if (!adtMachineLinks_) adtMachineLinks_ = std::make_shared<pom2::AdtMachineLinks>();
    // A //c has no cassette sockets (docs/adt_server_plan.md § 2c).
    const bool cassetteJacks = !pom2::profileConfig(activeProfile).noPhysicalSlots;
    MachineAccess machine(*controller, *devicePanelCoordinator_, *settings, *adtMachineLinks_, cassetteJacks,
                          show(pom2::PanelId::SlotConfig), window);
    adtProServer_->render(open, *settings, settingsReadOnly(), machine);
}
// KIOSK draws no panel (renderFrame returns first): what the window follows
// — the one button's sequence, the events, a disk copied — goes on here.
void MainWindow::tickAdtProServer()
{
    if (!adtProServer_ || !settings || !controller || !devicePanelCoordinator_) return;
    if (!adtMachineLinks_) adtMachineLinks_ = std::make_shared<pom2::AdtMachineLinks>();
    const bool cassetteJacks = !pom2::profileConfig(activeProfile).noPhysicalSlots;
    MachineAccess machine(*controller, *devicePanelCoordinator_, *settings, *adtMachineLinks_, cassetteJacks,
                          show(pom2::PanelId::SlotConfig), window);
    adtProServer_->background(*settings, settingsReadOnly(), machine);
}

bool MainWindow::routeAdtProDrop(int count, const char** paths, bool atPointer)
{
    // Only onto the window itself, under the drop point, so a disk dropped
    // on a drive still goes to the drive — and never a file that comes with
    // no point (a Finder double-click, the Dock icon: onFileDrop's
    // atPointer false), which is opened and booted whatever window is in
    // front. Runs inside glfwPollEvents, between two frames: the window's
    // place is the one it was drawn at.
    // Kiosk draws no panel: a disk dropped there is the screen's.
    if (!adtProServer_ || kioskMode()) return false;
    double x = 0, y = 0;
    if (atPointer && window) glfwGetCursorPos(window, &x, &y);
    if (!adtProServer_->takesDrop(atPointer && window, static_cast<float>(x), static_cast<float>(y)))
        return false;
    // A file dropped ON this window is this window's, taken or not: left
    // to the caller, a disk the window refused (a .dsk, or any file while a
    // server runs) was inserted in a drive and the emulated Apple II cold-
    // booted on it. What is not taken is said in step 2.
    for (int i = 0; i < count; ++i)
        if (paths[i] && !adtProServer_->offerVolume(paths[i])) adtProServer_->noteDropRefused(paths[i]);
    return true;
}
