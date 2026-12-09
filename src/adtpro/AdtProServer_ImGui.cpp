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

// The ADTPro Server window: what the server is set to (steps 1 and 2, or
// their summary while it runs), the bar at the top, and the layout. What to
// do on the Apple II (step 3) and the events: AdtProServer_Apple.cpp.

#include "adtpro/AdtProServer_ImGui.h"
#include "adtpro/AdtProServer_Widgets.h"

#include "HostAddresses.h"
#include "adtpro/AdtAdvice.h"
#include "adtpro/AdtLegacySettings.h"

#include "adtpro/AdtAudioCodec.h"
#include "adtpro/AdtBootstrap.h"
#include "adtpro/AdtGuestUdpBackend.h"
#include "AudioLineOutput.h"
#include "FilePathPicker.h"
#include "MediaNotch.h"
#include "Pom2Theme.h"
#include "Settings.h"
#include "Utf8Path.h"
#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

namespace pom2 {

using namespace adtui;

namespace {

namespace fs = std::filesystem;

// What a Super Serial Card's SW1 offers, plus the //c's and the USB speeds.
constexpr int kBauds[] = {300, 1200, 2400, 4800, 9600, 19200, 115200};
// The Speediboot speed is typed on the Apple as Ctrl-A <code>B: only the
// speeds that have a code.
constexpr int kBootBauds[] = {300, 1200, 2400, 4800, 9600, 19200};

// The folder is read to say what it holds: never more entries than this
// (the read is on the UI thread, when a path changes or a disk arrives).
constexpr std::size_t kFolderScanBound = 2000;
constexpr std::size_t kNamesShown = 8;
constexpr std::size_t kMachineLogMax = 64;

std::string lowerExtension(const fs::path& file)
{
    std::string ext = utf8(file.extension());
    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return ext;
}

// What VSDrive serves: a ProDOS-order volume.
bool isVolume(const std::string& path)
{
    const std::string ext = lowerExtension(fsPath(path));
    return ext == ".po" || ext == ".hdv" || ext == ".2mg";
}

// What the folder's summary counts as a disk: what the ADTPro client can be
// sent (AdtEngine's image reader) and what it leaves there (.nib).
bool isDiskImage(const fs::path& file)
{
    const std::string ext = lowerExtension(file);
    return ext == ".dsk" || ext == ".do" || ext == ".po" || ext == ".hdv" || ext == ".2mg" ||
           ext == ".2img" || ext == ".nib";
}

std::string portLabel(const AdtMachinePort& p)
{
    if (p.builtIn)
        return p.slot == 1 ? "//c printer port (slot 1)" : p.slot == 2 ? "//c modem port (slot 2)"
                           : "//c serial port (slot " + std::to_string(p.slot) + ")";
    return "Super Serial Card in slot " + std::to_string(p.slot);
}

// One of this computer's sound devices: the system's default first ("" as
// saved), then each by the name the system gives it.
std::string deviceName(const std::vector<AudioEndpoint>& list, const std::string& chosen)
{
    std::string fallback = "System default";
    bool listed = chosen.empty();
    for (const AudioEndpoint& e : list) {
        if (e.isDefault) fallback += " (" + e.name + ")";
        listed = listed || e.name == chosen;
    }
    return chosen.empty() ? fallback : listed ? chosen : chosen + "  (not connected)";
}

void deviceCombo(const char* id, const std::vector<AudioEndpoint>& list, std::string& chosen)
{
    if (!ImGui::BeginCombo(id, deviceName(list, chosen).c_str())) return;
    const std::string fallback = deviceName(list, "");
    if (ImGui::Selectable(fallback.c_str(), chosen.empty())) chosen.clear();
    for (const AudioEndpoint& e : list)
        if (ImGui::Selectable(e.name.c_str(), e.name == chosen)) chosen = e.name;
    ImGui::EndCombo();
}

// A label and its value on one line of the summary, the value wrapped.
void summaryRow(const char* label, const std::string& value)
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextDisabled("%s", label);
    ImGui::TableNextColumn();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(value.c_str());
    ImGui::PopTextWrapPos();
}

} // namespace

// The shell's opener: ImGui's own (a browser has none — nothing happens).
void AdtMachineAccess::openFolder(const std::string& path)
{
    ImGuiPlatformIO& io = ImGui::GetPlatformIO();
    if (io.Platform_OpenInShellFn) (void)io.Platform_OpenInShellFn(ImGui::GetCurrentContext(), path.c_str());
}

int AdtProServerPanel::sscBaudCode(int baud)
{
    switch (baud) {
    case 300:   return 6;
    case 600:   return 7;
    case 1200:  return 8;
    case 1800:  return 9;
    case 2400:  return 10;
    case 3600:  return 11;
    case 4800:  return 12;
    case 7200:  return 13;
    case 9600:  return 14;
    case 19200: return 15;
    default:    return -1;
    }
}

AdtProServerPanel::AdtProServerPanel(const Settings& settings)
{
    target_ = settings.getString("adtpro_target", "real") == "machine" ? Target::Machine : Target::Real;
    port_ = settings.getString("adtpro_port", "");
    baud_ = settings.getInt("adtpro_baud", SerialPort::kDefaultBaud);
    if (baud_ <= 0) baud_ = SerialPort::kDefaultBaud;
    bootBaud_ = settings.getInt("adtpro_boot_baud", 9600);
    if (sscBaudCode(bootBaud_) < 0) bootBaud_ = 9600;
    handshake_ = settings.getBool("adtpro_handshake", false);
    machineSlot_ = settings.getInt("adtpro_machine_slot", 2);
    realSlot_ = std::clamp(settings.getInt("adtpro_real_slot", 2), 1, 7);
    realIIc_ = settings.getBool("adtpro_real_iic", false);
    folder_ = settings.getString("adtpro_folder", "");
    volume_[0] = settings.getString("adtpro_volume1", "");
    volume_[1] = settings.getString("adtpro_volume2", "");
    readOnly_[0] = settings.getBool("adtpro_read_only1", false);
    readOnly_[1] = settings.getBool("adtpro_read_only2", false);
    // File work, once, on the UI thread with no machine lock held: the
    // folder a fresh install serves (the ADTPro disks copied in), and the
    // Speediboot files.
    const std::string cable = settings.getString("adtpro_cable", "serial");
    cable_ = cable == "ethernet" ? Cable::Ethernet : cable == "cassette" ? Cable::Cassette : Cable::Serial;
    udpLan_ = settings.getBool("adtpro_udp_lan", false);
    udpReachChosen_ = settings.has("adtpro_udp_lan");
    udpPort_ = settings.getInt("adtpro_udp_port", adtudp::kPort);
    if (udpPort_ < 1 || udpPort_ > 65535) udpPort_ = adtudp::kPort;
    machineNetSlot_ = settings.getInt("adtpro_machine_net_slot", 3);
    soundIn_ = settings.getString("adtpro_audio_input", "");
    soundOut_ = settings.getString("adtpro_audio_output", "");
    soundVolume_ = std::clamp(settings.getFloat("adtpro_audio_volume", 0.8f), 0.05f, 1.0f);
    notify_ = settings.getBool("adtpro_notify", true);
    // Coming from v1.3.1: its per-card VSDrive files are the drafts until
    // this window has saved its own (AdtLegacySettings.h).
    if (const AdtLegacyVsDrive old = adtLegacyVsDrive(settings); old.slot != 0) {
        volume_ = old.volumes;
        readOnly_ = old.readOnly;
        if (!settings.has("adtpro_target")) target_ = Target::Machine;
        if (!settings.has("adtpro_machine_slot")) machineSlot_ = old.slot;
    }
    if (folder_.empty()) folder_ = defaultAdtFolder();
    bootstrap_ = loadAdtBootstrapFiles(bootstrapError_);
    refreshPorts();
}

void AdtProServerPanel::setPreview(const Preview& preview)
{
    preview_ = std::make_unique<Preview>(preview);
    if (preview.replacePorts) {
        ports_ = preview.ports;
        // The preview's list is the whole truth: a port chosen from the
        // host's own list (the constructor's) is not in it.
        port_ = ports_.empty() ? std::string() : ports_.front().path;
    }
    if (preview.replaceSound) {
        inputs_ = preview.inputs;
        outputs_ = preview.outputs;
        soundListed_ = true;
    }
    playTitle_ = preview.playTitle;
    playTotal_ = preview.playTotal;
    lanAddresses_ = preview.lanAddresses;
    directAddresses_ = preview.directAddresses;
}

void AdtProServerPanel::refreshSound()
{
    soundListed_ = true;
    if (preview_ && preview_->replaceSound) return;
    // Two short questions to the sound system, on this thread: when the
    // cassette cable is first shown and on Refresh, never every frame.
    std::string inError, outError;
    inputs_ = AudioCaptureDevice::listInputs(&inError);
    outputs_ = AudioLineOutput::listOutputs(&outError);
    soundListError_ = !inError.empty() ? inError : outError;
}

const AdtProServerPanel::BootFile& AdtProServerPanel::bootFile(AdtAudioBoot which)
{
    BootFile& b = bootFiles_[static_cast<std::size_t>(which)];
    if (!b.tried) {
        // Once: a small file read, and its tape's length (which encodes it).
        b.tried = true;
        b.ok = loadAdtAudioBootFile(which, b.file, b.error);
        if (b.ok) b.seconds = b.file.seconds(adtaudio::kBootstrapLeaderCycles);
    }
    return b;
}

AdtHost::Transport AdtProServerPanel::transportOf(Cable cable)
{
    return cable == Cable::Ethernet ? AdtHost::Transport::Udp
           : cable == Cable::Cassette ? AdtHost::Transport::Audio : AdtHost::Transport::Serial;
}

void AdtProServerPanel::refreshPorts()
{
    if (preview_ && preview_->replacePorts) return;
    // Every device a cable could be on (an adapter of any make), a FujiNet
    // last: it is no serial cable.
    ports_ = SerialPort::enumerateCables();
    // Nothing chosen yet: the first one, so that a first-time user with
    // one adapter has nothing to choose — when its name says adapter (on a
    // Mac the list also holds paired Bluetooth devices: never preselected).
    if (port_.empty() && !ports_.empty() && SerialPort::isLikelyAdapter(ports_.front().path))
        port_ = ports_.front().path;
}

void AdtProServerPanel::refreshDiskFacts(bool force)
{
    std::string key = shownFolder_ + '\n' + shownVolume_[0] + '\n' + shownVolume_[1];
    if (!force && key == facts_.key) return;
    DiskFacts f;
    f.key = std::move(key);
    std::error_code ec;
    const fs::path dir = fsPath(shownFolder_);
    f.folderExists = !shownFolder_.empty() && fs::is_directory(dir, ec);
    if (f.folderExists) {
        std::vector<std::pair<std::string, unsigned long long>> names;
        std::size_t seen = 0;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (++seen > kFolderScanBound) { f.truncated = true; break; }
            if (!isDiskImage(it->path())) continue;
            std::error_code sizeError;
            const auto bytes = it->file_size(sizeError);
            names.emplace_back(utf8(it->path().filename()), sizeError ? 0ull : static_cast<unsigned long long>(bytes));
        }
        std::sort(names.begin(), names.end());
        f.images = names.size();
        if (names.size() > kNamesShown) names.resize(kNamesShown);
        f.listed = std::move(names);
    }
    for (std::size_t d = 0; d < 2; ++d) {
        f.volumeMissing[d] = !shownVolume_[d].empty() && !fs::is_regular_file(fsPath(shownVolume_[d]), ec);
        // The notch on the disk (MediaNotch.h): a file this computer
        // write-protects is served protected whatever the tick says.
        f.volumeLocked[d] = !shownVolume_[d].empty() && !f.volumeMissing[d] && mediaFileIsReadOnly(shownVolume_[d]);
        if (!shownVolume_[d].empty() && !f.volumeMissing[d])
            f.volumeProblem[d] = VsDriveProtocol::volumeProblem(shownVolume_[d]);
    }
    facts_ = std::move(f);
}

bool AdtProServerPanel::takesDrop(bool atPointer, float x, float y) const
{
    // Only a drop that has a place: with no pointer (a Finder double-click,
    // a file dropped on the Dock icon) the file is opened, not put in a field.
    // Only when the window was drawn last frame (kiosk draws no panel: its
    // old place must not swallow a disk meant for the screen), and only
    // when it is the window in FRONT at that point — the cached hovered
    // window is stale during an OS drag, so it is looked up.
    if (!shown_ || !atPointer || ImGui::GetFrameCount() - shownFrame_ > 1) return false;
    if (!(x >= x0_ && x < x1_ && y >= y0_ && y < y1_)) return false;
    ImGuiWindow* hovered = nullptr;
    ImGuiWindow* under = nullptr;
    ImGui::FindHoveredWindowEx(ImVec2(x, y), false, &hovered, &under);
    return hovered && hovered->RootWindowDockTree == rootWindow_;
}

namespace {

// What ADTPro can SEND to the Apple II, as the engine reads it
// (AdtEngine.cpp loadImage): a 140 KB .dsk / .do, a .po / .hdv, a .2mg.
bool isSendable(const fs::path& file)
{
    const std::string ext = lowerExtension(file);
    return ext == ".dsk" || ext == ".do" || ext == ".po" || ext == ".hdv" || ext == ".2mg" || ext == ".2img";
}

// A disk image all the same, that ADTPro cannot send (a nibble image, a
// flux image): said as such, not as "not a disk image".
bool isOtherDiskImage(const fs::path& file)
{
    const std::string ext = lowerExtension(file);
    return ext == ".nib" || ext == ".woz" || ext == ".a2r" || ext == ".moof" || ext == ".d13" || ext == ".edd";
}

// A name already in the folder, letter case aside: the engine finds a file
// the Apple II names in any case, so two names that differ only by case
// would be one disk to it.
bool nameTaken(const fs::path& dir, const std::string& name)
{
    std::error_code ec;
    std::string want = name;
    for (char& c : want) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::string have = utf8(it->path().filename());
        for (char& c : have) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (have == want) return true;
    }
    return false;
}

} // namespace

// The drop note: the files of ONE drop say each their own line (the
// callback hands them over between two frames, at one ImGui time).
void AdtProServerPanel::noteDrop(const std::string& text, bool ok)
{
    const double now = ImGui::GetTime();
    if (!dropNote_.empty() && now == dropNoteAt_) {
        dropNote_ += "\n" + text;
        dropNoteOk_ = dropNoteOk_ && ok;
    } else {
        dropNote_ = text;
        dropNoteOk_ = ok;
    }
    dropNoteAt_ = now;
}

bool AdtProServerPanel::offerVolume(const std::string& path)
{
    const bool serving = anyServing_ || host_.state() == AdtHost::State::Serving;
    if (isVolume(path) && !serving) {
        for (std::size_t d = 0; d < 2; ++d)
            if (!volume_[d].empty() && fsPath(volume_[d]).lexically_normal() == fsPath(path).lexically_normal()) {
                noteDrop(fileName(path) + " is drive " + std::to_string(d + 1) + " already.", true);
                return true;
            }
        const size_t drive = volume_[0].empty() ? 0 : volume_[1].empty() ? 1 : 0;
        volume_[drive] = path;
        noteDrop(fileName(path) + " is drive " + std::to_string(drive + 1) + " (step 2).", true);
        return true;
    }
    const fs::path file = fsPath(path);
    if (isOtherDiskImage(file)) {
        noteDrop(fileName(path) + " was not copied: ADTPro sends .dsk, .do, .po, .hdv and .2mg disk images "
                 "to the Apple II, not this kind.", false);
        return true;
    }
    return isSendable(file) && copyIntoFolder(path);
}

// A disk image dropped on the window goes into the disk folder — the one the
// server shown uses — where ADTPro's DIR lists it and RECEIVE sends it.
// Never over a file already there, whatever the letter case: "NAME (2).DSK"
// instead. A file small enough to copy on this thread (a disk image, read
// and written once); a copy that fails is removed, not left half written.
bool AdtProServerPanel::copyIntoFolder(const std::string& path)
{
    // [C] The engine sends at most 65535 blocks (AdtEngine.cpp loadImage):
    // 32 MiB.
    constexpr std::uintmax_t kMaxCopy = 65535ull * 512;
    const std::string name = fileName(path);
    const std::string folder = shownFolder_.empty() ? folder_ : shownFolder_;
    std::error_code ec;
    const fs::path from = fsPath(path), dir = fsPath(folder);
    if (folder.empty() || !fs::is_directory(dir, ec)) {
        noteDrop(name + " was not copied: choose a disk folder in step 2 first.", false);
        return true;
    }
    const std::uintmax_t bytes = fs::file_size(from, ec);
    if (ec || bytes == 0 || bytes > kMaxCopy) {
        noteDrop(name + " was not copied: it cannot be read, or it is larger than ADTPro can send (32 MB).",
                 false);
        return true;
    }
    if (fs::equivalent(from.parent_path(), dir, ec)) {
        noteDrop(name + " is already in the disk folder.", true);
        return true;
    }
    fs::path to = dir / from.filename();
    for (int n = 2; nameTaken(dir, utf8(to.filename())) && n < 100; ++n)
        to = dir / fsPath(utf8(from.stem()) + " (" + std::to_string(n) + ")" + utf8(from.extension()));
    if (nameTaken(dir, utf8(to.filename())) || !fs::copy_file(from, to, fs::copy_options::none, ec) || ec) {
        const std::string why = ec ? ": " + ec.message() : std::string();
        std::error_code rm;
        if (ec && fs::exists(to, rm)) fs::remove(to, rm);
        noteDrop(name + " could not be copied into the disk folder" + why + ".", false);
        return true;
    }
    noteDrop("Copied into the disk folder as " + utf8(to.filename()) +
                 ". On the Apple II: R (RECEIVE) in ADTPro, then that name.",
             true);
    facts_.key.clear();   // the folder's list is read again
    return true;
}

void AdtProServerPanel::noteDropRefused(const std::string& path)
{
    noteDrop(fileName(path) + " was not taken: it is not a disk image. A disk image dropped here goes "
             "into the disk folder; a .po, .hdv or .2mg file becomes a drive (step 2).",
             false);
}

namespace {
struct PendingNotice { std::string text; bool error; };
std::vector<PendingNotice>& pendingMachineNotices()
{
    static std::vector<PendingNotice> notices;   // UI thread only
    return notices;
}
} // namespace

void AdtProServerPanel::postMachineNotice(const std::string& text, bool error)
{
    pendingMachineNotices().push_back({text, error});
}

const AdtMachinePort* AdtProServerPanel::chosenPort(const std::vector<AdtMachinePort>& ports) const
{
    for (const AdtMachinePort& p : ports)
        if (p.slot == machineSlot_) return &p;
    return ports.empty() ? nullptr : &ports.front();
}

int AdtProServerPanel::appleSlot(const AdtMachinePort* port) const
{
    if (target_ == Target::Machine && port) return port->slot;
    // A //c's port and a IIgs's modem port are slot 2 (docs/adt_server_plan.md § 2).
    return realIIc_ ? 2 : realSlot_;
}

bool AdtProServerPanel::appleIsIIc(const AdtMachinePort* port) const
{
    return target_ == Target::Machine ? (port && port->builtIn) : realIIc_;
}

AdtEngine::Config AdtProServerPanel::engineConfig()
{
    AdtEngine::Config c;
    c.folder = folder_;
    c.volumes = volume_;
    c.readOnly = readOnly_;
    c.bootstrap = bootstrap_;
    return c;
}

AdtProServerPanel::Live AdtProServerPanel::gather(AdtMachineAccess& machine, const AdtMachinePort* port)
{
    Live l;
    if (target_ == Target::Machine && cable_ != Cable::Serial)
        l.link = cable_ == Cable::Ethernet ? machine.ethernet(machineNetSlot_) : machine.cassette();
    if (preview_) {
        l.state = preview_->state;
        l.error = preview_->error;
        l.status = preview_->status;
        l.log = preview_->log;
        l.udp = preview_->udp;
        l.audio = preview_->audio;
        l.haveStatus = l.state != AdtHost::State::Idle || !l.log.empty();
        return l;
    }
    if (target_ == Target::Real) {
        // Each of these takes the host's (or the engine's, the link's) own mutex.
        l.state = host_.state();
        if (l.state == AdtHost::State::Failed) l.error = host_.lastError();
        // An error of a server on ANOTHER cable is not this cable's: its
        // advice would be for the wrong one, and it would hide what this
        // cable still needs (Not ready).
        if (l.state == AdtHost::State::Failed && host_.transport() != transportOf(cable_)) {
            l.state = AdtHost::State::Idle;
            l.error.clear();
        }
        l.log = host_.log();
        if (l.state != AdtHost::State::Idle || !l.log.empty()) { l.status = host_.status(); l.haveStatus = true; }
        if (host_.transport() == AdtHost::Transport::Udp) l.udp = host_.udpStatus();
        if (host_.transport() == AdtHost::Transport::Audio) l.audio = host_.audioStatus();
        return l;
    }
    // What happened while no window looked (a restart at launch that failed).
    if (auto& pending = pendingMachineNotices(); !pending.empty()) {
        for (const PendingNotice& n : pending) {
            if (machineLog_.size() >= kMachineLogMax) machineLog_.erase(machineLog_.begin());
            machineLog_.push_back(n.text);
            if (n.error) { machineError_ = n.text; machineErrorKey_.clear(); }
        }
        pending.clear();
    }
    bool serving = false;
    if (cable_ == Cable::Serial) {
        if (port && port->serving) {
            serving = true;
            if (AdtEngine* e = machine.engine(port->slot)) { l.status = e->status(); l.haveStatus = true; }
        }
    } else if (l.link.serving) {
        serving = true;
        l.status = l.link.status;
        l.haveStatus = true;
    }
    const auto say = [this](const std::string& line) {
        if (machineLog_.size() >= kMachineLogMax) machineLog_.erase(machineLog_.begin());
        machineLog_.push_back(line);
    };
    // A server that went away with no Stop pressed: the machine changed
    // under it (MainWindow::stopAdtMachineLinks, a session load). Said once;
    // it is not restarted. Only for the same Apple II, cable and slot.
    const std::string seenKey = std::to_string(static_cast<int>(cable_)) + ":" +
                                std::to_string(cable_ == Cable::Serial ? (port ? port->slot : 0)
                                               : cable_ == Cable::Ethernet ? machineNetSlot_ : 0);
    if (seenKey != machineSeenKey_) { machineSeenKey_ = seenKey; machineSeenServing_ = false; }
    if (machineSeenServing_ && !serving && !machineStopAsked_)
        say("Stopped: the Apple II in POM2 was changed (its cards in Slot Configuration, another "
            "Apple II model, or a session was loaded). Press Start to serve it again.");
    machineSeenServing_ = serving;
    if (!serving) machineStopAsked_ = false;
    if (serving) {
        l.state = AdtHost::State::Serving;
        // A volume whose writes now go to a copy (AdtEngine::Status::notice).
        if (l.haveStatus && l.status.notices != machineNotices_) {
            machineNotices_ = l.status.notices;
            if (!l.status.notice.empty()) say(l.status.notice);
        }
        // The emulated machine's servers have no log of their own here:
        // what they were seen doing, one line per change.
        if (l.haveStatus && l.status.activity != machineActivity_) {
            machineActivity_ = l.status.activity;
            if (machineLog_.size() >= kMachineLogMax) machineLog_.erase(machineLog_.begin());
            machineLog_.push_back(machineActivity_);
        }
    } else if (!machineError_.empty() && (machineErrorKey_.empty() || machineErrorKey_ == seenKey)) {
        l.state = AdtHost::State::Failed;
        l.error = machineError_;
    }
    l.log = machineLog_;
    return l;
}

std::string AdtProServerPanel::whyNotReady(AdtMachineAccess& machine, const AdtMachinePort* port) const
{
#ifdef __EMSCRIPTEN__
    (void)machine; (void)port;
    return "Not available in the browser: it has no serial port, no network socket and no sound "
           "input. Use the desktop version of POM2.";
#else
    if (std::string why = heldProblem(); !why.empty()) return why;
    if (std::string why = connectionProblem(machine, port); !why.empty()) return why;
    return disksProblem();
#endif
}

// One image, one writer: a file ANOTHER running server holds is not given to
// this one (the servers' own claims say the same, later and in their words —
// AdtVolumeClaim.h).
std::string AdtProServerPanel::heldProblem() const
{
    const auto same = [](const std::string& a, const std::string& b) {
        return !a.empty() && !b.empty() && fsPath(a).lexically_normal() == fsPath(b).lexically_normal();
    };
    for (const std::string& mine : volume_)
        for (const Held& h : held_)
            if (same(mine, h.path))
                return fileName(mine) + " is being served to " + h.who + ". Stop that server first, or "
                       "choose another file in step 2.";
    return {};
}

std::string AdtProServerPanel::connectionProblem(AdtMachineAccess& machine, const AdtMachinePort* port) const
{
    if (target_ == Target::Real) {
        if (cable_ == Cable::Serial && port_.empty())
            return "Choose a serial port in step 1 (or type its name in Advanced settings > Port name).";
        if (cable_ == Cable::Ethernet && (udpPort_ < 1 || udpPort_ > 65535))
            return "Choose a port number between 1 and 65535 in step 1.";
        if (cable_ == Cable::Ethernet && !udpReachChosen_) return "Choose who may connect in step 1.";
    } else {
        if (cable_ == Cable::Serial && !port) return "The Apple II in POM2 has no serial port: see step 1.";
        if (cable_ == Cable::Ethernet && !machine.ethernet(machineNetSlot_).present)
            return "The Apple II in POM2 has no network card: see step 1.";
        if (cable_ == Cable::Cassette && !machine.hasCassette())
            return "The Apple II in POM2 has no cassette sockets: see step 1.";
    }
    return {};
}

std::string AdtProServerPanel::disksProblem() const
{
    if (folder_.empty() && volume_[0].empty() && volume_[1].empty()) return "Choose a folder in step 2.";
    // What the server would refuse a moment later, or serve as nothing
    // (step 2 already says it; Start must not be offered over it). The
    // facts are those of the drafts while nothing runs.
    if (!folder_.empty() && !facts_.folderExists)
        return "The disk folder of step 2 does not exist. Choose another one there.";
    for (std::size_t d = 0; d < 2; ++d) {
        if (volume_[d].empty()) continue;
        if (facts_.volumeMissing[d])
            return "The file of drive " + std::to_string(d + 1) + " does not exist. Choose another one in step 2, or clear it.";
        if (!facts_.volumeProblem[d].empty())
            return fileName(volume_[d]) + " " + facts_.volumeProblem[d] + " Choose another file for drive " +
                   std::to_string(d + 1) + " in step 2, or clear it.";
    }
    return {};
}

AdtProServerPanel::Live AdtProServerPanel::prepare(Settings& settings, bool readOnly, AdtMachineAccess& machine,
                                                   const std::vector<AdtMachinePort>& ports)
{
    const AdtMachinePort* port = chosenPort(ports);
    // The real Apple II has ONE server: while it runs, its cable is the one shown.
    const bool realRuns = !preview_ && host_.state() == AdtHost::State::Serving;
    if (realRuns && target_ == Target::Real)
        cable_ = host_.transport() == AdtHost::Transport::Udp ? Cable::Ethernet
                 : host_.transport() == AdtHost::Transport::Audio ? Cable::Cassette : Cable::Serial;
    // The emulated machine's network card: the one saved, else the first.
    const std::vector<AdtMachineNetCard> cards = machine.networkCards();
    bool haveCard = false;
    for (const AdtMachineNetCard& c : cards) haveCard = haveCard || c.slot == machineNetSlot_;
    if (!haveCard && !cards.empty()) machineNetSlot_ = cards.front().slot;
    Live live = gather(machine, port);
    settingsNow_ = &settings;
    readOnlyNow_ = readOnly;
    const std::string followKey = std::string(target_ == Target::Real ? "real/" : "machine/") +
                                  std::to_string(static_cast<int>(cable_));
    followEvents(live.log, followKey);
    followTransfer(machine, live, followKey);
    followAutoStart(machine, port);

    // Every server that runs, and the files it holds — but the one this
    // window is showing: no drop changes a field while any runs
    // (offerVolume), and none of their files goes to another (whyNotReady).
    held_.clear();
    machineServing_ = false;
    const bool onMachine = target_ == Target::Machine;
    const auto hold = [&](const std::array<std::string, 2>& volumes, const char* who, bool shownHere) {
        if (shownHere) return;
        for (const std::string& v : volumes)
            if (!v.empty()) held_.push_back({v, who});
    };
    if (realRuns) hold(host_.config().volumes, "the real Apple II", !onMachine);
    for (const AdtMachinePort& p : ports) {
        if (!p.serving) continue;
        machineServing_ = true;
        hold(p.volumes, "the Apple II inside POM2, on its serial port",
             onMachine && cable_ == Cable::Serial && port && p.slot == port->slot);
    }
    for (const AdtMachineNetCard& c : cards) {
        const AdtMachineLink l = machine.ethernet(c.slot);
        if (!l.serving) continue;
        machineServing_ = true;
        hold(l.volumes, "the Apple II inside POM2, on its network card",
             onMachine && cable_ == Cable::Ethernet && c.slot == machineNetSlot_);
    }
    if (const AdtMachineLink l = machine.cassette(); l.serving) {
        machineServing_ = true;
        hold(l.volumes, "the Apple II inside POM2, on its cassette sockets", onMachine && cable_ == Cable::Cassette);
    }
    anyServing_ = realRuns || machineServing_;
    // Step 2 shows what the running server holds — the emulated card's may
    // have been restarted at launch from its own settings, and the drafts
    // may have been edited for the other Apple II since — else the drafts.
    if (target_ == Target::Machine && cable_ == Cable::Serial && port && port->serving) {
        shownFolder_ = port->folder;
        shownVolume_ = port->volumes;
        shownReadOnly_ = port->readOnly;
    } else if (target_ == Target::Machine && cable_ != Cable::Serial && live.link.serving) {
        shownFolder_ = live.link.folder;
        shownVolume_ = live.link.volumes;
        shownReadOnly_ = live.link.readOnly;
    } else if (target_ == Target::Real && !preview_ && live.busy()) {
        // AdtHost::config is written by start(), on this thread.
        shownFolder_ = host_.config().folder;
        // What is really served: the `.guest-…` copy once a write was
        // diverted, read-only when the file could not be opened to write.
        for (std::size_t d = 0; d < 2; ++d) {
            const std::string served = host_.vsDrivePath(d);
            shownVolume_[d] = served.empty() ? host_.config().volumes[d] : served;
            shownReadOnly_[d] = host_.config().volumes[d].empty() ? false : host_.vsDriveReadOnly(d);
        }
    } else {
        shownFolder_ = folder_;
        shownVolume_ = volume_;
        shownReadOnly_ = readOnly_;
    }

    // What step 2 says about the folder and the files: read again when a
    // path changed (not while it is being typed), when the server started or
    // stopped, and when a disk arrived.
    // And every two seconds: a disk added or removed by another program,
    // a folder created, shows without a change here.
    const bool changed = live.state != lastState_ || live.status.transfers != factsTransfers_ ||
                         ImGui::GetTime() - factsAt_ > 2.0;
    lastState_ = live.state;
    factsTransfers_ = live.status.transfers;
    if (changed || !pathEdited_) {
        if (changed) factsAt_ = ImGui::GetTime();
        refreshDiskFacts(changed);
    }
    return live;
}

void AdtProServerPanel::background(Settings& settings, bool readOnly, AdtMachineAccess& machine)
{
    shown_ = false;
    const std::vector<AdtMachinePort> ports = machine.ports();
    (void)prepare(settings, readOnly, machine, ports);
    settingsNow_ = nullptr;
}

void AdtProServerPanel::stop()
{
    host_.stop();
    shown_ = false;
    // The window closing is not "the machine changed": no such line.
    machineSeenServing_ = false;
    autoStart_.cancel();
}

void AdtProServerPanel::render(bool& open, Settings& settings, bool readOnly, AdtMachineAccess& machine)
{
    ImGui::SetNextWindowSize(ImVec2(em() * 44.0f, em() * 54.0f), ImGuiCond_FirstUseEver);
    shown_ = false;
    // Every frame, drawn or not (a hidden dock tab, a collapsed window): the
    // servers are followed before the window is.
    const std::vector<AdtMachinePort> ports = machine.ports();
    const Live live = prepare(settings, readOnly, machine, ports);
    const AdtMachinePort* port = chosenPort(ports);
    if (!ImGui::Begin("ADTPro Server###AdtProServer", &open)) {
        settingsNow_ = nullptr;
        ImGui::End();
        return;
    }
    // Where a dropped file lands (takesDrop): read now, used between frames.
    shown_ = true;
    shownFrame_ = ImGui::GetFrameCount();
    rootWindow_ = ImGui::GetCurrentWindow()->RootWindowDockTree;
    const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    x0_ = at.x; y0_ = at.y; x1_ = at.x + size.x; y1_ = at.y + size.y;

    // The bar stays at the top; below it the steps scroll. Wide enough, the
    // setup (1-2) on the left and the Apple II's side (3) on the right, each
    // scrolling alone — what is done on the Apple II stays beside what the
    // server is set to.
    drawStatusBar(settings, readOnly, machine, port, live);
    ImGui::Spacing();
    const float avail = ImGui::GetContentRegionAvail().x;
    if (avail >= em() * 60.0f) {
        const float left = std::floor((avail - ImGui::GetStyle().ItemSpacing.x) * 0.46f);
        if (ImGui::BeginChild("setup", ImVec2(left, 0))) drawSetup(machine, ports, port, live);
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("apple", ImVec2(0, 0))) {
            drawOnTheApple(machine, port, live);
            drawEvents(live);
        }
        ImGui::EndChild();
    } else {
        if (ImGui::BeginChild("body", ImVec2(0, 0))) {
            drawSetup(machine, ports, port, live);
            drawOnTheApple(machine, port, live);
            drawEvents(live);
        }
        ImGui::EndChild();
    }
    settingsNow_ = nullptr;
    ImGui::End();
}

// Steps 1 and 2 — or, while the server shown runs, what it uses.
void AdtProServerPanel::drawSetup(AdtMachineAccess& machine, const std::vector<AdtMachinePort>& ports,
                                  const AdtMachinePort* port, const Live& live)
{
#ifdef __EMSCRIPTEN__
    wrapped(colour(palette().warn),
            "Not available in the browser: a web page has no serial port, no network socket and "
            "no sound input, and the server cannot run there. Use the desktop version of POM2.");
#endif
    if (live.busy()) {
        drawSummary(machine, ports, port, live);
        return;
    }
    dim("Copy disks between an Apple II and this computer over a cable, with the ADTPro program "
        "on the Apple II. Set steps 1 and 2, press Start at the top, then follow step 3.");
    drawConnection(machine, ports, false);
    drawDisks(machine);
}

// Which Apple II: on one line. The choice can change while one side serves:
// the other side's server goes on, and its controls come back when it is
// chosen again.
void AdtProServerPanel::drawTarget()
{
    const bool realBusy = !preview_ && host_.state() == AdtHost::State::Serving;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Apple II");
    ImGui::SameLine(0.0f, em());
    if (ImGui::RadioButton("A real one", target_ == Target::Real)) target_ = Target::Real;
    tip("An Apple II on your desk, linked to this computer by the cable.");
    if (realBusy) { ImGui::SameLine(); ImGui::TextColored(colour(palette().ok), "(running)"); }
    flow("The one inside POM2");
    if (ImGui::RadioButton("The one inside POM2", target_ == Target::Machine)) target_ = Target::Machine;
    tip("To try ADTPro without any hardware: the emulated Apple II talks to this server "
        "through its emulated serial card, network card or cassette sockets.");
    if (machineServing_) { ImGui::SameLine(); ImGui::TextColored(colour(palette().ok), "(running)"); }
}

// ── 1  Connection ──────────────────────────────────────────────────────────

void AdtProServerPanel::drawConnection(AdtMachineAccess& machine, const std::vector<AdtMachinePort>& ports,
                                       bool busy)
{
    const std::string todo = connectionProblem(machine, chosenPort(ports));
    section("1", "Connection", todo.empty() ? 1 : -1, todo);

    // The cable: three, each with its own few settings below. It cannot
    // change under a running server.
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Cable");
    ImGui::SameLine(0.0f, em());
    ImGui::BeginDisabled(busy);
    if (ImGui::RadioButton("Serial", cable_ == Cable::Serial)) cable_ = Cable::Serial;
    ImGui::EndDisabled();
    tip("A serial cable between the Apple II's serial card (or a //c's serial port) and this "
        "computer, usually through a USB-to-serial adapter. The fastest and the simplest.");
    flow("Ethernet (network)");
    ImGui::BeginDisabled(busy);
    if (ImGui::RadioButton("Ethernet (network)", cable_ == Cable::Ethernet)) cable_ = Cable::Ethernet;
    ImGui::EndDisabled();
    tip("Through the network, for an Apple II with an Uthernet network card.");
    flow("Cassette (audio cables)");
    ImGui::BeginDisabled(busy);
    if (ImGui::RadioButton("Cassette (audio cables)", cable_ == Cable::Cassette)) cable_ = Cable::Cassette;
    ImGui::EndDisabled();
    tip("Two ordinary audio cables between the Apple II's cassette sockets and this computer's "
        "sound sockets. Slow, but it needs no card in the Apple II (not for a //c or a IIgs: "
        "they have no cassette sockets).");
    drawTarget();
    ImGui::Spacing();

    ImGui::BeginDisabled(busy);
    if (target_ == Target::Machine) drawMachineCable(machine, ports);
    else if (cable_ == Cable::Serial) drawRealPort();
    else if (cable_ == Cable::Ethernet) drawRealEthernet();
    else drawRealCassette();
    ImGui::EndDisabled();
}

// The Apple II inside POM2: what each cable plugs into there.
void AdtProServerPanel::drawMachineCable(AdtMachineAccess& machine, const std::vector<AdtMachinePort>& ports)
{
    if (cable_ == Cable::Serial) {
        if (ports.empty()) {
            wrapped(colour(palette().warn),
                    "The Apple II in POM2 has no serial port at the moment. Plug a Super Serial "
                    "Card into a slot (slot 2 is the usual one), or switch to an Apple //c, which "
                    "has one built in.");
            if (ImGui::Button("Open Slot Configuration...")) machine.openSlotConfig();
            return;
        }
        const Form form{"Serial port"};
        const AdtMachinePort* chosen = chosenPort(ports);
        form.label("Serial port");
        fillWidth();
        if (ImGui::BeginCombo("##machineport", chosen ? portLabel(*chosen).c_str() : "")) {
            for (const AdtMachinePort& p : ports)
                if (ImGui::Selectable(portLabel(p).c_str(), chosen && p.slot == chosen->slot))
                    machineSlot_ = p.slot;
            ImGui::EndCombo();
        }
        form.under();
        dim("Nothing else to set: the speed is the one the Apple II sets on its port.");
        return;
    }
    if (cable_ == Cable::Ethernet) {
        const std::vector<AdtMachineNetCard> cards = machine.networkCards();
        if (cards.empty() && !machine.hasCassette()) {
            // A //c (the one profile with no cassette sockets): no slots either.
            wrapped(colour(palette().warn),
                    "The Apple II in POM2 is a //c at the moment: it has no slot for a network card. "
                    "Choose another cable, or another Apple II in the Machine menu.");
            return;
        }
        if (cards.empty()) {
            wrapped(colour(palette().warn),
                    "The Apple II in POM2 has no network card at the moment. Plug an Uthernet or "
                    "an Uthernet II into a slot.");
            if (ImGui::Button("Open Slot Configuration...")) machine.openSlotConfig();
            return;
        }
        const Form form{"Network card"};
        std::string shown;
        for (const AdtMachineNetCard& c : cards)
            if (c.slot == machineNetSlot_) shown = c.name;
        form.label("Network card");
        fillWidth();
        if (ImGui::BeginCombo("##machinenet", shown.c_str())) {
            for (const AdtMachineNetCard& c : cards)
                if (ImGui::Selectable(c.name.c_str(), c.slot == machineNetSlot_)) machineNetSlot_ = c.slot;
            ImGui::EndCombo();
        }
        form.under();
        dim(std::string("No real network is used: POM2 answers inside the emulator, at the address ") +
            AdtGuestUdpBackend::serviceAddressText() +
            ". The Apple II needs the Ethernet version of ADTPro (step 3).");
        return;
    }
    if (!machine.hasCassette()) {
        wrapped(colour(palette().warn),
                "The Apple II in POM2 is a //c at the moment, and a //c has no cassette sockets. "
                "Choose another cable, or another Apple II in the Machine menu.");
        return;
    }
    dim("Nothing to plug in or to set: the server takes the cassette recorder's place on the "
        "Apple II in POM2. No sound is played, and it runs at the emulated machine's own pace. "
        "While it runs the recorder itself does nothing (LOAD and SAVE to tape): it comes back "
        "when the server is stopped or this window is closed.");
}

// A real Apple II on a serial cable: the host's port, the speed, and which
// Apple II it is (for step 3's instructions).
void AdtProServerPanel::drawRealPort()
{
    const Form form{"Serial port", "Speed", "My Apple II", "Card slot"};
    const float refresh = buttonWidth("Refresh");

    bool listed = false;
    std::string shown = "Choose a port";
    for (const auto& p : ports_)
        if (p.path == port_) { listed = true; shown = p.description.empty() ? p.path : p.description; }
    if (!listed && !port_.empty()) shown = port_ + "  (not connected)";

    form.label("Serial port",
               "The plug of this computer the Apple II's cable goes into - usually a "
               "USB-to-serial adapter. Unplug it and click Refresh to see which one it is.");
    fillWidth(refresh);
    if (ImGui::BeginCombo("##port", shown.c_str())) {
        if (ImGui::IsWindowAppearing()) refreshPorts();
        for (const auto& p : ports_) {
            const std::string label = p.description.empty() ? p.path : p.description;
            if (ImGui::Selectable(label.c_str(), p.path == port_)) port_ = p.path;
            if (!p.description.empty() && p.description != p.path) tip(p.path.c_str());
        }
        if (ports_.empty()) ImGui::TextDisabled("No serial port found");
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) refreshPorts();
    tip("Look again for serial ports, after plugging the adapter in.");
    if (ports_.empty()) {
        form.under();
        wrapped(colour(palette().warn),
                "No serial port found on this computer. Plug in the USB-to-serial adapter "
                "(install its driver if the system asks for one), then click Refresh. If it is "
                "plugged in and still not listed, type its name in Advanced settings > Port name, "
                "below.");
    } else if (!listed && !port_.empty()) {
        form.under();
        wrapped(colour(palette().warn),
                "The port used last time is not in the list. Plug its adapter in and click "
                "Refresh, or choose another port. (A name typed in Advanced settings > Port name "
                "is used as it is.)");
    }

    form.label("Speed", kHelpSpeed);
    fillWidth(form.stacked ? 0.0f : refresh);
    const auto speedLabel = [](int b) {
        return std::to_string(b) + (b == SerialPort::kDefaultBaud ? "  (fastest, the usual choice)"
                                    : b == 19200 ? "  (ADTPro's slower speed)" : "");
    };
    if (ImGui::BeginCombo("##speed", speedLabel(baud_).c_str())) {
        for (int b : kBauds)
            if (ImGui::Selectable(speedLabel(b).c_str(), b == baud_)) baud_ = b;
        ImGui::EndCombo();
    }
    if (baud_ != 19200 && baud_ != 115200) {
        form.under();
        wrapped(colour(palette().warn), "ADTPro on the Apple II offers 115200 and 19200 only.");
    }

    form.label("My Apple II", "Only used to show the right instructions in step 3.");
    fillWidth(form.stacked ? 0.0f : refresh);
    const char* const kinds[] = {"Apple II, II+ or //e with a Super Serial Card",
                                 "Apple //c or IIgs (built-in serial port)"};
    if (ImGui::BeginCombo("##kind", kinds[realIIc_ ? 1 : 0])) {
        if (ImGui::Selectable(kinds[0], !realIIc_)) realIIc_ = false;
        if (ImGui::Selectable(kinds[1], realIIc_)) realIIc_ = true;
        ImGui::EndCombo();
    }
    if (!realIIc_) {
        form.label("Card slot",
                   "The slot of the Apple II the Super Serial Card is in, counted 1 to 7 from "
                   "the left as seen from the keyboard. Slot 2 is the usual one. Only used to "
                   "show the right instructions in step 3.");
        fillWidth(form.stacked ? 0.0f : refresh);
        const auto slotLabel = [](int s) {
            return "Slot " + std::to_string(s) + (s == 2 ? "  (the usual one)" : "");
        };
        if (ImGui::BeginCombo("##slot", slotLabel(realSlot_).c_str())) {
            for (int s = 1; s <= 7; ++s)
                if (ImGui::Selectable(slotLabel(s).c_str(), s == realSlot_)) realSlot_ = s;
            ImGui::EndCombo();
        }
    }

    if (preview_ && preview_->openFolds) ImGui::SetNextItemOpen(true);
    if (ImGui::TreeNode("Advanced settings")) {
        const Form more{"Start-up speed", "Port name"};
        more.label("Start-up speed",
                   "The speed used only while an Apple II with no disk is being started "
                   "(Speediboot, step 3). 9600 is ADTPro's own; the number to type on the "
                   "Apple II follows it.");
        fillWidth(more.stacked ? 0.0f : refresh);
        if (ImGui::BeginCombo("##bootspeed", std::to_string(bootBaud_).c_str())) {
            for (int b : kBootBauds)
                if (ImGui::Selectable(std::to_string(b).c_str(), b == bootBaud_)) bootBaud_ = b;
            ImGui::EndCombo();
        }
        more.label("Port name",
                   "For a serial port that is not in the list: its device name, as the system "
                   "spells it (/dev/cu.usbserial-1420, /dev/ttyUSB0, COM3).");
        fillWidth(more.stacked ? 0.0f : refresh);
        filePathInput("##device", port_);
        wrappedCheckbox("##handshake", "Hardware handshaking (RTS/CTS)", &handshake_);
        ImGui::SameLine();
        helpMark("ADTPro's \"hardware handshaking\" option, off by default. Leave it off unless "
                 "your cable carries the RTS and CTS wires and ADTPro on the Apple II is set to "
                 "use them. The link is always 8 data bits, no parity, 1 stop bit.");
        ImGui::TreePop();
    }
}

// A real Apple II on the network: who may call, and (advanced) on which port.
void AdtProServerPanel::drawRealEthernet()
{
    dim("The Apple II needs an Uthernet network card on the same network as this computer, and "
        "the Ethernet version of ADTPro (step 3).");
    // NOTHING IS PRESELECTED, and Start waits for the choice (whyNotReady).
    // The two defaults one could ship are both wrong for somebody who does
    // not know networks: "this computer only" is the safe bind and makes the
    // one use this section exists for — a real Apple II — fail in silence
    // (it can never reach 127.0.0.1); "my local network" works and opens a
    // file server with no password to the network without the user having
    // said so. So the user says so, once, with both consequences in front of
    // them; the choice is then remembered (`adtpro_udp_lan`). AdtUdpLink's
    // own default stays the safe bind.
    const Form form{"Who may connect"};
    const char* const reach[] = {"A program on this computer only", "An Apple II on my local network"};
    form.label("Who may connect", kHelpOpen);
    fillWidth();
    if (ImGui::BeginCombo("##reach", !udpReachChosen_ ? "Choose..." : reach[udpLan_ ? 1 : 0])) {
        if (ImGui::Selectable(reach[1], udpReachChosen_ && udpLan_)) { udpLan_ = true; udpReachChosen_ = true; }
        if (ImGui::Selectable(reach[0], udpReachChosen_ && !udpLan_)) { udpLan_ = false; udpReachChosen_ = true; }
        ImGui::EndCombo();
    }
    form.under();
    if (!udpReachChosen_)
        wrapped(colour(palette().warn),
                "Choose who may connect. A real Apple II needs \"An Apple II on my local network\": "
                "the other choice is only for a program running on this same computer.");
    else if (udpLan_)
        wrapped(colour(palette().warn),
                "While the server runs, any device on your local network can read and write the "
                "disk folder and the files of step 2: ADTPro has no password. Use this on a "
                "network you trust, and stop the server when you are done. Addresses from the "
                "Internet are never answered.");
    else
        dim("Only a program on this computer can reach the server (another emulator, for a "
            "try). A real Apple II needs \"An Apple II on my local network\".");
    if (preview_ && preview_->openFolds) ImGui::SetNextItemOpen(true);
    if (ImGui::TreeNode("Advanced settings")) {
        const Form more{"Network port"};
        more.label("Network port",
                   "The UDP port the server listens on. ADTPro on the Apple II always calls "
                   "6502: change it only for a program that calls another one.");
        ImGui::SetNextItemWidth(em() * 8.0f);
        ImGui::InputInt("##udpport", &udpPort_, 0);
        udpPort_ = std::clamp(udpPort_, 1, 65535);
        ImGui::TreePop();
    }
}

// A real Apple II on two audio cables: this computer's two sound devices and
// how loud; which cable goes where is folded away once read.
void AdtProServerPanel::drawRealCassette()
{
    if (!soundListed_) refreshSound();
    dim("Two audio cables between the Apple II's cassette sockets and this computer's sound "
        "sockets. An Apple II, II+ or //e: a //c and a IIgs have no cassette sockets.");
    if (preview_ && preview_->openFolds) ImGui::SetNextItemOpen(true);
    if (ImGui::TreeNode("How to connect the two cables")) {
        dim("Two audio cables with 3.5 mm plugs:");
        bullet("this computer's headphone or line OUT  to  the Apple II's CASSETTE IN socket");
        bullet("the Apple II's CASSETTE OUT socket  to  this computer's microphone or line IN");
        dim("The first time, the system may ask whether POM2 may use the microphone: allow it. What "
            "is heard from the Apple II is shown in the bar at the top while the server runs.");
        dim("While POM2 plays to the real Apple II, the sound of the Apple II inside POM2 is switched "
            "off (it could go down the same cable), and comes back when the playing ends. Other "
            "programs of this computer are not: keep them quiet meanwhile.");
        ImGui::TreePop();
    }
    const Form form{"Sound output", "Sound input", "Volume"};
    const float refresh = buttonWidth("Refresh");
    form.label("Sound output", "Where POM2 plays to the Apple II: the socket the first cable is in.");
    fillWidth(refresh);
    deviceCombo("##soundout", outputs_, soundOut_);
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) refreshSound();
    tip("Look again for sound devices, after plugging one in.");
    form.label("Sound input",
               "Where POM2 listens to the Apple II: the socket the second cable is in. A line "
               "input is best; a microphone socket usually works.");
    fillWidth(form.stacked ? 0.0f : refresh);
    deviceCombo("##soundin", inputs_, soundIn_);
    form.label("Volume",
               "How loud POM2 plays to the Apple II. Set this computer's own output volume to "
               "about half as well; if the Apple II answers ERR, try louder, then quieter.");
    fillWidth(form.stacked ? 0.0f : refresh);
    int percent = static_cast<int>(std::lround(soundVolume_ * 100.0f));
    if (ImGui::SliderInt("##volume", &percent, 5, 100, "%d %%")) soundVolume_ = static_cast<float>(percent) / 100.0f;
    if (!soundListError_.empty())
        wrapped(colour(palette().warn), "This computer's sound devices could not be listed: " + soundListError_ + ".");
    else if (inputs_.empty())
        wrapped(colour(palette().warn),
                "No sound input found on this computer: the Apple II cannot be heard. Plug in a "
                "microphone or line input (a USB sound adapter will do), then click Refresh.");
}

// ── 2  Disks on this computer ──────────────────────────────────────────────

// A path shown by its end — the name the user knows it by — in a frame that
// looks like a field; a click turns it into the field, to type a path.
// `which`: 0 the folder, 1-2 the drives. True while it is being typed in.
bool AdtProServerPanel::pathField(int which, const char* id, std::string& path, float trailing, const char* empty)
{
    fillWidth(trailing);
    const float w = ImGui::CalcItemWidth();
    if (pathEditing_[which]) {
        const bool focusing = pathFocus_ == which;
        if (focusing) { ImGui::SetKeyboardFocusHere(); pathFocus_ = -1; }
        ImGui::SetNextItemWidth(w);
        filePathInput((std::string("##") + id).c_str(), path);
        const bool active = ImGui::IsItemActive();
        if (!active && !focusing) pathEditing_[which] = false;
        return active;
    }
    const ImGuiStyle& st = ImGui::GetStyle();
    const std::string shown = path.empty() ? std::string(empty) : pathTail(path, w - 2 * st.FramePadding.x);
    ImGui::PushStyleColor(ImGuiCol_Button, st.Colors[ImGuiCol_FrameBg]);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, st.Colors[ImGuiCol_FrameBgHovered]);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, st.Colors[ImGuiCol_FrameBgActive]);
    if (path.empty()) ImGui::PushStyleColor(ImGuiCol_Text, colour(palette().textDim));
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    if (ImGui::Button((shown + "###" + id).c_str(), ImVec2(w, 0))) {
        pathEditing_[which] = true;
        pathFocus_ = which;
    }
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(path.empty() ? 4 : 3);
    tip(path.empty() ? std::string("Click to type a path") + (nativeFileDialogAvailable() ? ", or use Browse..." : ".")
                     : path + "\n\nClick to type another path.");
    return false;
}

// The disk images of the folder, a few with their sizes, in as many columns
// as fit; and a button that shows the folder on this computer.
void AdtProServerPanel::drawFolderContents(AdtMachineAccess& machine, const std::string& folder)
{
    if (folder.empty()) {
        wrapped(colour(palette().warn), "No folder chosen: disks cannot be copied either way.");
        return;
    }
    if (!facts_.folderExists) {
        wrapped(colour(palette().warn), "This folder does not exist. Choose another one.");
        return;
    }
    if (facts_.images == 0) {
        dim(facts_.truncated ? "A very large folder; no disk image among its first files."
                             : "No disk image here yet. Disks copied from the Apple II will arrive here.");
    } else {
        dim(std::to_string(facts_.images) + (facts_.truncated ? "+" : "") +
            (facts_.images == 1 ? " disk image:" : " disk images:"));
        const int columns = std::clamp(static_cast<int>(ImGui::GetContentRegionAvail().x / (em() * 15.0f)), 1, 3);
        if (ImGui::BeginTable("##images", columns * 2, ImGuiTableFlags_SizingFixedFit)) {
            for (int c = 0; c < columns; ++c) {
                ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("size", ImGuiTableColumnFlags_WidthFixed);
            }
            for (std::size_t i = 0; i < facts_.listed.size(); ++i) {
                if (i % static_cast<std::size_t>(columns) == 0) ImGui::TableNextRow();
                ImGui::TableNextColumn();
                // On the Apple II inside POM2 a click copies the name, to
                // paste after ADTPro's RECEIVE (Ctrl+V); a real Apple II
                // has it typed on its keyboard, so there it is plain text.
                if (target_ == Target::Machine) {
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(facts_.listed[i].first.c_str())) {
                        ImGui::SetClipboardText(facts_.listed[i].first.c_str());
                        copiedName_ = facts_.listed[i].first;
                        copiedNameAt_ = ImGui::GetTime();
                    }
                    ImGui::PopID();
                    tip("Click to copy this name, then paste it into the Apple II in POM2 (Ctrl+V) "
                        "when ADTPro asks for it after R (RECEIVE).");
                } else {
                    ImGui::TextUnformatted(facts_.listed[i].first.c_str());
                }
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", byteSize(facts_.listed[i].second).c_str());
            }
            ImGui::EndTable();
        }
        if (facts_.images > facts_.listed.size())
            dim("and " + std::to_string(facts_.images - facts_.listed.size()) + " more.");
        if (!copiedName_.empty() && ImGui::GetTime() - copiedNameAt_ < 5.0)
            wrapped(colour(palette().ok), "Copied: " + copiedName_);
    }
#ifndef __EMSCRIPTEN__
    if (ImGui::SmallButton("Open the folder")) machine.openFolder(folder);
    tip("Shows this folder on this computer, to add or take disk images.");
#else
    (void)machine;
#endif
}

void AdtProServerPanel::drawDisks(AdtMachineAccess& machine)
{
    std::string todo = heldProblem();
    if (todo.empty()) todo = disksProblem();
    section("2", "Disks on this computer", todo.empty() ? 1 : -1, todo);
    const float browse = browseWidth();
    pathEdited_ = false;

    const Form form{"Disk folder", "Drive 1", "Drive 2"};
    form.label("Disk folder",
               "The folder of this computer where disks are kept as files (disk images). A "
               "disk copied from the Apple II arrives here; the Apple II chooses from here "
               "the disk it wants to receive. It never sees anything outside this folder.");
    ImGui::PushID("folder");
    pathEdited_ = pathField(0, "folder", folder_, browse, "Choose a folder") || pathEdited_;
    browseFolderPath("Choose the folder where disks are kept", folder_);
    ImGui::PopID();
    form.under();
    ImGui::BeginGroup();
    drawFolderContents(machine, folder_);
    ImGui::EndGroup();

    ImGui::Spacing();
    ImGui::TextUnformatted("Files used as Apple II drives - optional");
    ImGui::SameLine();
    helpMark(kHelpVsDrive);
    const float clear = buttonWidth("Clear");
    for (std::size_t d = 0; d < 2; ++d) {
        ImGui::PushID(static_cast<int>(d));
        form.label(d == 0 ? "Drive 1" : "Drive 2");
        pathEdited_ = pathField(static_cast<int>(d) + 1, "volume", volume_[d], browse + clear, "No file") || pathEdited_;
        browseFilePath(false, d == 0 ? "Choose the file used as drive 1" : "Choose the file used as drive 2",
                       "po,hdv,2mg", volume_[d]);
        ImGui::SameLine();
        ImGui::BeginDisabled(volume_[d].empty());
        if (ImGui::Button("Clear")) volume_[d].clear();
        ImGui::EndDisabled();
        tip("Use no file for this drive.");
        if (!volume_[d].empty()) {
            form.under();
            // A file this computer write-protects is served protected
            // whatever the tick: shown ticked, and why it cannot be unticked.
            const bool locked = facts_.volumeLocked[d];
            bool ticked = readOnly_[d] || locked;
            ImGui::BeginDisabled(locked);
            if (wrappedCheckbox("##protect",
                                "Protect " + fileName(volume_[d]) + ": the Apple II can read it, not change it",
                                &ticked) && !locked)
                readOnly_[d] = ticked;
            ImGui::EndDisabled();
            if (locked)
                tip("This file is write-protected on this computer, so the Apple II cannot change "
                    "it whatever is ticked here. To let it, remove the file's write protection "
                    "(the Disk Library's menu, or the system's file properties).");
            if (facts_.volumeMissing[d]) {
                form.under();
                wrapped(colour(palette().warn), "This file does not exist.");
            } else if (!facts_.volumeProblem[d].empty()) {
                form.under();
                wrapped(colour(palette().warn), "This file " + facts_.volumeProblem[d]);
            } else if (fileName(volume_[d]).find(".guest-") != std::string::npos) {
                form.under();
                wrapped(colour(palette().warn),
                        "This is a copy POM2 made: the file first chosen was changed, write-protected "
                        "or removed by another program while it was served, so it was left as it was "
                        "and what the Apple II writes goes here. Recent events has the line.");
            }
        }
        ImGui::PopID();
    }
    if (volume_[0].empty() && volume_[1].empty())
        dim("Leave these empty if you only want to copy disks. A .po, .hdv or .2mg file can "
            "also be dropped on this window.");
    // A file dropped here: what became of it, for half a minute.
    if (!dropNote_.empty()) {
        if (ImGui::GetTime() - dropNoteAt_ > 30.0) dropNote_.clear();
        else wrapped(colour(dropNoteOk_ ? palette().ok : palette().warn), dropNote_);
    }
    ImGui::Spacing();
    drawNotifyOption();
}

// One more disk copied: the system is asked for the user's attention.
void AdtProServerPanel::drawNotifyOption()
{
    if (wrappedCheckbox("##notify", "Signal when a disk has been copied, if POM2 is not in front", &notify_) &&
        settingsNow_ && !readOnlyNow_)
        settingsNow_->setBool("adtpro_notify", notify_);
    tip("The Dock icon bounces (macOS), the taskbar button flashes (Windows, Linux) - and the bar at "
        "the top says which disk, whatever this setting.");
}

// ── 3  Start the server ────────────────────────────────────────────────────

// Start the server the window shows. True when the start was ACCEPTED (the
// volumes claimed, the emulated machine's server in place): for the real
// Apple II the port, the socket or the sound devices are opened a moment
// later on the server's thread, and a failure there shows as the state.
bool AdtProServerPanel::startServer(AdtMachineAccess& machine, const AdtMachinePort* port)
{
    machineError_.clear();
    speedibootError_.clear();
    playError_.clear();
    playTitle_.clear();
    if (target_ == Target::Real) {
        AdtServer::Config c;
        c.port = port_;
        c.baud = baud_;
        c.bootBaud = bootBaud_;
        c.hardwareFlow = handshake_;
        c.folder = folder_;
        c.volumes = volume_;
        c.readOnly = readOnly_;
        c.bootstrap = bootstrap_;
        bool ok = false;
        if (cable_ == Cable::Ethernet) {
            // Private addresses only, always; the choice is which of this
            // computer's interfaces listen (docs/adt_server_plan.md § 2b).
            AdtUdpLink::Config udp;
            udp.bindAddress = udpLan_ ? "0.0.0.0" : "127.0.0.1";
            udp.port = static_cast<uint16_t>(udpPort_);
            udp.privatePeersOnly = true;
            ok = host_.startUdp(c, udp);
        } else if (cable_ == Cable::Cassette) {
            AdtAudioLink::Config audio;
            audio.inputDevice = soundIn_;
            audio.outputDevice = soundOut_;
            audio.volume = soundVolume_;
            // POM2's own Apple II is muted while a transmission plays: it
            // may share the output socket (AudioLineOutput.h).
            audio.onPlaying = machine.emulatorSoundHook();
            ok = host_.startAudio(c, audio);
        } else {
            ok = host_.start(c);
        }
        // Not a refusal that start reports as a Failed state (a volume
        // refused at its claim; the browser, which has none of the three).
        return ok && host_.state() != AdtHost::State::Failed;
    }
    machineLog_.clear();
    machineActivity_.clear();
    machineNotices_ = 0;
    bool started = false;
    std::string where;
    if (cable_ == Cable::Serial) {
        if (!port) return false;
        machineErrorKey_ = std::to_string(static_cast<int>(cable_)) + ":" + std::to_string(port->slot);
        started = machine.start(port->slot, engineConfig(), machineError_);
        where = "the " + portLabel(*port);
    } else if (cable_ == Cable::Ethernet) {
        machineErrorKey_ = std::to_string(static_cast<int>(cable_)) + ":" + std::to_string(machineNetSlot_);
        started = machine.startEthernet(machineNetSlot_, engineConfig(), machineError_);
        where = "the network card in slot " + std::to_string(machineNetSlot_);
    } else {
        machineErrorKey_ = std::to_string(static_cast<int>(cable_)) + ":0";
        started = machine.startCassette(engineConfig(), machineError_);
        where = "the cassette sockets";
    }
    if (started) machineLog_.push_back("Started on " + where);
    return started;
}

void AdtProServerPanel::stopServer(AdtMachineAccess& machine, const AdtMachinePort* port)
{
    playTitle_.clear();
    if (target_ == Target::Real) { host_.stop(); return; }
    machineStopAsked_ = true;
    if (cable_ == Cable::Serial) {
        // A server this window did not start (restarted at launch from the
        // card's own settings, as v1.3.1 saved them): what it served
        // becomes the drafts, so Start serves it again — not nothing.
        if (port && port->serving && volume_[0].empty() && volume_[1].empty()) {
            volume_ = port->volumes;
            readOnly_ = port->readOnly;
            if (!port->folder.empty()) folder_ = port->folder;
        }
        if (port) machine.stop(port->slot);
    }
    else if (cable_ == Cable::Ethernet) machine.stopEthernet(machineNetSlot_);
    else machine.stopCassette();
    machineLog_.push_back("Stopped");
}

// The choices are kept once the user has acted on them (a Start accepted).
void AdtProServerPanel::saveChoices(Settings& settings, const AdtMachinePort* port) const
{
    settings.setString("adtpro_target", target_ == Target::Real ? "real" : "machine");
    settings.setString("adtpro_cable", cable_ == Cable::Ethernet ? "ethernet"
                                       : cable_ == Cable::Cassette ? "cassette" : "serial");
    settings.setString("adtpro_port", port_);
    settings.setInt("adtpro_baud", baud_);
    settings.setInt("adtpro_boot_baud", bootBaud_);
    settings.setBool("adtpro_handshake", handshake_);
    settings.setInt("adtpro_machine_slot", port ? port->slot : machineSlot_);
    settings.setInt("adtpro_machine_net_slot", machineNetSlot_);
    settings.setInt("adtpro_real_slot", realSlot_);
    settings.setBool("adtpro_real_iic", realIIc_);
    if (udpReachChosen_) settings.setBool("adtpro_udp_lan", udpLan_);   // absent = never chosen
    settings.setInt("adtpro_udp_port", udpPort_);
    settings.setString("adtpro_audio_input", soundIn_);
    settings.setString("adtpro_audio_output", soundOut_);
    settings.setFloat("adtpro_audio_volume", soundVolume_);
    settings.setString("adtpro_folder", folder_);
    settings.setString("adtpro_volume1", volume_[0]);
    settings.setString("adtpro_volume2", volume_[1]);
    settings.setBool("adtpro_read_only1", readOnly_[0]);
    settings.setBool("adtpro_read_only2", readOnly_[1]);
}

// ── The bar at the top ─────────────────────────────────────────────────────

// Always in view: what the server is doing, the one button that starts or
// stops it, the progress, the error and what to do, the last event.
void AdtProServerPanel::drawStatusBar(Settings& settings, bool readOnly, AdtMachineAccess& machine,
                                      const AdtMachinePort* port, const Live& live)
{
    const Palette& pal = palette();
    const bool busy = live.busy();
    const std::string blocked = busy ? std::string() : whyNotReady(machine, port);

    // The state, in words and colour; under it what to do next.
    ImU32 dot = pal.ledOff;
    std::string head, hint;
    // A transfer in hand: a finished one (done = total) is not.
    const bool moving = busy && live.status.total > 0 && live.status.done < live.status.total;
    switch (live.state) {
    case AdtHost::State::Serving:
        head = live.haveStatus && !live.status.activity.empty() ? live.status.activity : "Running";
        dot = moving ? pal.ok : pal.info;
        if (!moving && cable_ == Cable::Serial) {
            const std::string where = target_ == Target::Real ? port_ : port ? portLabel(*port) : std::string();
            hint = "The server is listening on " + (where.empty() ? std::string("the serial port") : where) +
                   ". Now go to the Apple II: step 3.";
        }
        break;
    case AdtHost::State::Failed:
        head = "Error: " + (live.error.empty() ? std::string("the server stopped") : live.error);
        hint = adtAdviceFor(live.error,
                            cable_ == Cable::Ethernet ? AdtCableKind::Ethernet
                            : cable_ == Cable::Cassette ? AdtCableKind::Cassette : AdtCableKind::Serial,
                            target_ == Target::Machine);
        dot = pal.danger;
        break;
    case AdtHost::State::Idle:
        head = blocked.empty() ? "Stopped" : "Not ready";
        hint = blocked.empty() ? "Press Start, then follow step 3 on the Apple II." : blocked;
        dot = blocked.empty() ? pal.ledOff : pal.warn;
        break;
    }

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    const bool open = ImGui::BeginChild("##bar", ImVec2(0, 0),
                                        ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding |
                                            ImGuiChildFlags_Borders);
    ImGui::PopStyleColor();
    if (!open) { ImGui::EndChild(); return; }

    // The button on the right, or above the state when there is no room.
    const char* label = busy ? "Stop the server" : "Start the server";
    const float buttonW = std::max(buttonWidth(label) + em() * 2.0f, em() * 11.0f);
    const bool stacked = ImGui::GetContentRegionAvail().x < buttonW + em() * 16.0f;
    bool startClicked = false, stopClicked = false;
    const auto button = [&](float width) {
        const ImVec4 base = colour(busy ? pal.danger : pal.ok);
        const auto shade = [&](float k) { return ImVec4(base.x * k, base.y * k, base.z * k, 1.0f); };
        ImGui::PushStyleColor(ImGuiCol_Button, shade(0.42f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, shade(0.55f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, shade(0.68f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
        const ImVec2 size(width, ImGui::GetFrameHeight() * 1.7f);
        if (busy) {
            stopClicked = ImGui::Button(label, size);
        } else {
            ImGui::BeginDisabled(!blocked.empty());
            startClicked = ImGui::Button(label, size);
            ImGui::EndDisabled();
        }
        ImGui::PopStyleColor(4);
        if (!blocked.empty()) tip("Not ready yet. " + blocked);
    };

    if (stacked) button(-FLT_MIN);
    const bool table = !stacked && ImGui::BeginTable("##barcols", 2, ImGuiTableFlags_None);
    if (table) {
        ImGui::TableSetupColumn("state", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("button", ImGuiTableColumnFlags_WidthFixed, buttonW);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
    }

    indicatorDot(live.state != AdtHost::State::Idle || !blocked.empty(), dot, 5.0f);
    wrapped(live.state == AdtHost::State::Idle && blocked.empty() ? colour(pal.textDim) : colour(dot),
            capitalised(head));
    if (moving) {
        const float fraction = static_cast<float>(live.status.done) / static_cast<float>(live.status.total);
        // "block 123 of 280", "track 12 of 35" (AdtEngine::Status::unit).
        const char* unit = live.status.unit == AdtEngine::Status::Unit::Blocks   ? "block "
                           : live.status.unit == AdtEngine::Status::Unit::Tracks ? "track "
                                                                                 : "";
        char overlay[64];
        std::snprintf(overlay, sizeof overlay, "%s%u of %u  (%d %%)", unit, live.status.done, live.status.total,
                      static_cast<int>(fraction * 100.0f));
        // About how long it will still take, from the rate since it began.
        std::string text = overlay;
        if (secondsLeft_ >= 0.0)
            text += secondsLeft_ < 5.0 ? "  -  a few seconds left" : "  -  about " + duration(secondsLeft_) + " left";
        ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, 0), text.c_str());
    }
    if (busy) drawCableBar(machine, live);
    if (!hint.empty()) wrapped(colour(pal.text), hint);
    // A disk just copied, in green for a while; else the last thing the
    // server did (in amber when it went wrong); and the count since Start.
    const bool justCopied = busy && !copiedNote_.empty() && ImGui::GetTime() - copiedNoteAt_ < 20.0;
    if (justCopied) wrapped(colour(pal.ok), ICON_FA_CIRCLE_CHECK "  " + copiedNote_);
    else if (busy && !live.log.empty())
        wrapped(colour(eventIsError(live.log.back()) ? pal.warn : pal.textDim), "Last: " + capitalised(live.log.back()));
    if (busy && live.haveStatus && live.status.transfers > 0)
        dim(std::to_string(live.status.transfers) +
            (live.status.transfers == 1 ? " disk copied since Start." : " disks copied since Start."));
    // Said once, small: nobody has used it with a real Apple II yet.
    if (target_ == Target::Real) {
        ImGui::TextDisabled("Not yet tried with a real Apple II");
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        helpMark(kHelpUntried);
    }

    if (table) {
        ImGui::TableNextColumn();
        button(buttonW);
        ImGui::EndTable();
    }
    ImGui::EndChild();

    if (stopClicked && !preview_) stopServer(machine, port);
    if (startClicked && !preview_ && startServer(machine, port) && !readOnly) saveChoices(settings, port);
}

// The transfer under way and the disks copied, once a frame: the time left
// (from the rate since this transfer began, in this computer's time — what
// the user waits), and one more disk copied said in the bar and to the
// system.
void AdtProServerPanel::followTransfer(AdtMachineAccess& machine, const Live& live, const std::string& key)
{
    const double now = ImGui::GetTime();
    secondsLeft_ = -1.0;
    if (preview_) {
        secondsLeft_ = preview_->secondsLeft;
        if (!preview_->copiedNote.empty()) { copiedNote_ = preview_->copiedNote; copiedNoteAt_ = now; }
        return;
    }
    const AdtEngine::Status& st = live.status;
    if (live.busy() && st.total > 0) {
        const std::string tk = key + "|" + st.activity + "|" + std::to_string(st.total);
        if (tk != transferKey_ || st.done < transferDone0_) {
            transferKey_ = tk;
            transferT0_ = now;
            transferDone0_ = st.done;
        }
        const double dt = now - transferT0_;
        const unsigned moved = st.done - transferDone0_;
        if (dt >= 2.0 && moved > 0) secondsLeft_ = static_cast<double>(st.total - st.done) * dt / moved;
    } else {
        transferKey_.clear();
    }
    if (key != countKey_ || !live.haveStatus || st.transfers < countSeen_) {
        // Another server shown, or a new one: its count starts here, and a
        // note about the previous one's disk goes.
        if (key != countKey_) copiedNote_.clear();
        countKey_ = key;
        countSeen_ = live.haveStatus ? st.transfers : 0;
        return;
    }
    if (st.transfers > countSeen_) {
        countSeen_ = st.transfers;
        // The engine's own line for it, read with the count (Status::
        // lastCopied: "Sent GAMES.DSK (280 blocks)", "Received ..."), for
        // either Apple II.
        copiedNote_ = st.lastCopied.empty() ? std::string("A disk has been copied.") : st.lastCopied + ".";
        copiedNoteAt_ = now;
        if (notify_) machine.requestAttention();
    }
}

// In the bar, while the server runs on the cassette: what is heard, what is
// playing — and a cancel for it.
void AdtProServerPanel::drawCableBar(AdtMachineAccess& machine, const Live& live)
{
    const Palette& pal = palette();
    if (cable_ != Cable::Cassette) return;
    const bool playing = target_ == Target::Real ? live.audio.playing : live.link.sending;
    if (target_ == Target::Real) {
        const AdtAudioLink::Status& a = live.audio;
        if (!a.open) { dim("Opening the sound devices..."); return; }
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Heard from the Apple II");
        ImGui::SameLine();
        ImGui::ProgressBar(std::clamp(a.level, 0.0f, 1.0f), ImVec2(-FLT_MIN, ImGui::GetTextLineHeight()), "");
        tip("The level of the sound coming in from the Apple II's CASSETTE OUT socket, now. Playing "
            "through \"" + a.output + "\", listening on \"" + a.input + "\".");
        if (a.inputSilent) {
            wrapped(colour(pal.warn),
                    "Nothing at all comes from this sound input - not even noise. Either the system "
                    "does not let POM2 use the microphone, or the input is muted."
#ifdef __APPLE__
                    " On a Mac: System Settings > Privacy & Security > Microphone, allow POM2; "
                    "then check in Sound > Input that the input is not muted."
#else
                    " Look at the system's privacy settings for the microphone, and check that "
                    "the input is not muted."
#endif
                    " Then stop and start the server.");
        } else if (a.receiving) {
            wrapped(colour(pal.ok), "The Apple II is sending.");
        } else if (a.carrier) {
            wrapped(colour(pal.ok), "Signal heard from the Apple II.");
        }
        if (a.checksumErrors > 0)
            wrapped(colour(pal.warn),
                    std::to_string(a.checksumErrors) + " message(s) from the Apple II arrived damaged. "
                    "Check the cable from CASSETTE OUT, and this computer's input level.");
    }
    if (playing && !playTitle_.empty()) {
        playSeen_ = true;
        const float cancel = buttonWidth("Cancel");
        if (target_ == Target::Real && playTotal_ > 0.0) {
            const double left = std::clamp(live.audio.playSeconds, 0.0, playTotal_);
            wrapped(colour(pal.text), "Playing " + playTitle_ + " to the Apple II: " + duration(left) + " left.");
            ImGui::ProgressBar(static_cast<float>(1.0 - left / playTotal_),
                               ImVec2(std::max(em() * 6.0f, ImGui::GetContentRegionAvail().x - cancel), 0), "");
            ImGui::SameLine();
            if (ImGui::Button("Cancel") && !preview_) { host_.cancelAudioSend(); playTitle_.clear(); }
            tip("Stop playing. On the Apple II, press Ctrl-Reset to get the prompt back.");
        } else if (target_ != Target::Real) {
            // The emulated machine: the line says how far the Apple II has
            // read, in the machine's own time (AdtCassetteLine::Status).
            const double total = live.link.sendSeconds > 0.0 ? live.link.sendSeconds : playTotal_;
            const double left = std::clamp(total - live.link.sentSeconds, 0.0, total);
            if (live.link.sentSeconds <= 0.0)
                wrapped(colour(pal.text),
                        playTitle_ + " is ready (" + duration(total) + "). It starts when the Apple II "
                        "listens: type the line of step 3 there and press Return.");
            else
                wrapped(colour(pal.text),
                        "The Apple II in POM2 is reading " + playTitle_ + ": " + duration(left) +
                        " of its own time left.");
            ImGui::ProgressBar(total > 0.0 ? static_cast<float>(1.0 - left / total) : 0.0f,
                               ImVec2(std::max(em() * 6.0f, ImGui::GetContentRegionAvail().x - cancel), 0), "");
            ImGui::SameLine();
            if (ImGui::Button("Cancel") && !preview_) {
                machine.cancelCassette();
                playTitle_.clear();
                // The one button's sequence waits on that file: it stops
                // too, or it would type the next command into a half-read
                // ProDOS.
                if (autoStart_.running()) stopAutoStart(machine, "Cancelled while a file was played.");
            }
            tip("Stop sending. On the Apple II, press Ctrl-Reset to get the prompt back.");
        }
    } else if (playSeen_) {
        // It ended (or was cancelled): the line goes.
        playSeen_ = false;
        playTitle_.clear();
    }
}

// ── While the server runs: steps 1 and 2 in a few lines ───────────────────

void AdtProServerPanel::drawSummary(AdtMachineAccess& machine, const std::vector<AdtMachinePort>& ports,
                                    const AdtMachinePort* port, const Live& live)
{
    (void)ports;
    section("1-2", "What the server uses");
    drawTarget();

    std::string cable, details;
    if (target_ == Target::Real) {
        if (cable_ == Cable::Serial) {
            cable = "Serial";
            std::string shown = port_;
            for (const auto& p : ports_)
                if (p.path == port_ && !p.description.empty()) shown = p.description;
            details = shown + ", " + std::to_string(baud_) + " baud, " +
                      (realIIc_ ? std::string("an Apple //c or IIgs")
                                : "a Super Serial Card in slot " + std::to_string(realSlot_));
        } else if (cable_ == Cable::Ethernet) {
            cable = "Ethernet (network)";
            details = std::string(udpLan_ ? "an Apple II on the local network" : "a program on this computer only") +
                      ", port " + std::to_string(udpPort_);
        } else {
            cable = "Cassette (audio cables)";
            details = "out: " + deviceName(outputs_, soundOut_) + ", in: " + deviceName(inputs_, soundIn_) +
                      ", volume " + std::to_string(static_cast<int>(std::lround(soundVolume_ * 100.0f))) + " %";
        }
    } else {
        cable = cable_ == Cable::Serial ? "Serial" : cable_ == Cable::Ethernet ? "Ethernet (network)"
                                                                               : "Cassette (audio cables)";
        if (cable_ == Cable::Serial) details = port ? "the " + portLabel(*port) : std::string();
        else if (cable_ == Cable::Ethernet) details = "the network card in slot " + std::to_string(machineNetSlot_);
        else details = "the cassette sockets";
    }
    std::string folder = shownFolder_.empty() ? std::string("none") : fileName(shownFolder_);
    if (facts_.folderExists)
        folder += "  (" + std::to_string(facts_.images) + (facts_.images == 1 ? " disk image)" : " disk images)");
    std::string drives;
    for (std::size_t d = 0; d < 2; ++d) {
        drives += (d ? ",  drive 2: " : "drive 1: ");
        drives += shownVolume_[d].empty() ? std::string("none")
                                          : fileName(shownVolume_[d]) + (shownReadOnly_[d] ? " (protected)" : "");
    }
    if (ImGui::BeginTable("##summary", 2, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
        summaryRow("Cable", cable + (details.empty() ? "" : ": " + details));
        summaryRow("Disk folder", folder);
        if (!shownFolder_.empty() && ImGui::IsItemHovered()) tip(shownFolder_);
        summaryRow("Drives", drives);
        ImGui::EndTable();
    }

    // To change anything the server stops: asked first, it may be busy.
    if (ImGui::Button("Change the settings...")) ImGui::OpenPopup("Stop the server?###adtchange");
    tip("The server stops while the settings are changed; press Start again afterwards.");
#ifndef __EMSCRIPTEN__
    if (!shownFolder_.empty() && facts_.folderExists) {
        ImGui::SameLine();
        if (ImGui::Button("Open the folder")) machine.openFolder(shownFolder_);
        tip("Shows the disk folder on this computer.");
    }
#endif
    // Over this window, not the middle of the screen.
    ImGui::SetNextWindowPos(ImVec2((x0_ + x1_) * 0.5f, (y0_ + y1_) * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Stop the server?###adtchange", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(em() * 24.0f);
        ImGui::TextUnformatted(live.status.total > 0 && live.status.done < live.status.total
                                   ? "A disk is on its way: stopping the server now interrupts it, and "
                                     "the Apple II will report an error. Stop it anyway?"
                                   : "The server stops while you change the settings. ADTPro on the "
                                     "Apple II waits; press Start again when you are done.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button("Stop the server")) {
            if (!preview_) stopServer(machine, port);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Keep it running")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (!dropNote_.empty()) {
        if (ImGui::GetTime() - dropNoteAt_ > 30.0) dropNote_.clear();
        else wrapped(colour(dropNoteOk_ ? palette().ok : palette().warn), dropNote_);
    }
    drawNotifyOption();
    drawCableHelp(live);
}

// Under the summary, while the server runs on Ethernet: who called, and what
// to tell ADTPro.
void AdtProServerPanel::drawCableHelp(const Live& live)
{
    const Palette& pal = palette();
    if (cable_ != Cable::Ethernet) return;
    ImGui::Spacing();
    if (target_ == Target::Machine) {
        wrapped(colour(pal.text),
                std::string("In ADTPro on the Apple II in POM2: press G (CONFIG), set SERVER IP ADDR to ") +
                    AdtGuestUdpBackend::serviceAddressText() +
                    ", then accept the screen with Return - that is what starts the network card.");
        dim("With no network chosen for the card (Slot Configuration), also set CONFIGURE DHCP "
            "to NO, LOCAL IP ADDR to 10.0.2.15 and NETMASK to 255.255.255.0.");
        return;
    }
    const AdtUdpLink::Status& u = live.udp;
    if (!u.bound) { dim("Opening the network port..."); return; }
    if (u.peer.empty()) dim("Listening on " + u.address + ". No Apple II has called yet.");
    else wrapped(colour(pal.ok), "An Apple II is connected, from " + u.peer + ".");
    if (udpLan_) {
        // This computer's addresses on a local network (HostAddresses.h),
        // asked of the system once a second: a cable plugged in while
        // the window is open shows up.
        if (ImGui::GetTime() - lanAddressesAt_ > 1.0) {
            lanAddressesAt_ = ImGui::GetTime();
            if (!preview_) {
                lanAddresses_ = hostLanAddresses();
                directAddresses_ = hostLinkLocalAddresses();
            }
        }
        if (lanAddresses_.empty() && !directAddresses_.empty()) {
            // One cable straight to the Apple II, no router: the
            // computer gave itself a 169.254 address ([B] RFC 3927).
            // The server answers it (AdtUdpEnvelope.h isPrivateAddress).
            std::string list;
            for (const std::string& a : directAddresses_) list += (list.empty() ? "" : "   or   ") + a;
            wrapped(colour(pal.text),
                    "This computer has only a direct-cable address (no router gave it one). On the "
                    "Apple II, in ADTPro: press G (CONFIG), type this as SERVER IP ADDR:");
            wrapped(colour(pal.ok), "    " + list);
            dim("Then, on the same screen: CONFIGURE DHCP = NO, LOCAL IP ADDR = an address that "
                "begins the same way (169.254.) and ends differently, NETMASK = 255.255.0.0; "
                "accept with Return.");
        } else if (lanAddresses_.empty()) {
            wrapped(colour(pal.warn),
                    "This computer has no network address at the moment: connect it (cable or "
                    "Wi-Fi) to the network the Apple II is on, or to the Apple II itself.");
        } else {
            std::string list;
            for (const std::string& a : lanAddresses_) list += (list.empty() ? "" : "   or   ") + a;
            wrapped(colour(pal.text),
                    "On the Apple II, in ADTPro: press G (CONFIG), type this as SERVER IP ADDR, "
                    "then accept the screen with Return:");
            wrapped(colour(pal.ok), "    " + list);
            if (lanAddresses_.size() > 1)
                dim("This computer is on several networks: use the address that begins like "
                    "the Apple II's own.");
        }
    } else {
        wrapped(colour(pal.text),
                "In ADTPro, in the other emulator on this computer: press G (CONFIG), set "
                "SERVER IP ADDR to 127.0.0.1, then accept the screen with Return.");
    }
    if (u.refused > 0)
        wrapped(colour(pal.warn),
                std::to_string(u.refused) + " call(s) refused: from an address outside your local "
                "network, or from a second Apple II while the first is connected.");
}

} // namespace pom2
