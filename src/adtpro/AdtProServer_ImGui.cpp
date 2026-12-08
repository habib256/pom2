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

#include "adtpro/AdtProServer_ImGui.h"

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

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <system_error>
#include <utility>

namespace pom2 {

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
constexpr std::size_t kNamesShown = 3;
constexpr std::size_t kMachineLogMax = 64;

float em() { return ImGui::GetFontSize(); }
ImVec4 colour(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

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

std::string fileName(const std::string& path)
{
    const std::string name = utf8(fsPath(path).filename());
    return name.empty() ? path : name;
}

// A tooltip of wrapped text on the item just drawn — a disabled one too,
// which is where the user asks "why can I not click this?".
void tip(const char* text)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) return;
    if (!ImGui::BeginTooltip()) return;
    ImGui::PushTextWrapPos(em() * 26.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

void helpMark(const char* text)
{
    ImGui::TextDisabled("(?)");
    tip(text);
}

void wrapped(const ImVec4& c, const std::string& text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void dim(const std::string& text) { wrapped(colour(palette().textDim), text); }

float buttonWidth(const char* label)
{
    const ImGuiStyle& st = ImGui::GetStyle();
    return ImGui::CalcTextSize(label).x + 2 * st.FramePadding.x + st.ItemSpacing.x;
}

float browseWidth() { return nativeFileDialogAvailable() ? buttonWidth("Browse...") : 0.0f; }

// The next field takes the rest of the line but `trailing` (the buttons
// after it), and never less than a few characters.
void fillWidth(float trailing = 0.0f)
{
    ImGui::SetNextItemWidth(std::max(em() * 6.0f, ImGui::GetContentRegionAvail().x - trailing));
}

// A column of labels with their fields at one x. Below a width there is no
// room for both: the label goes above its field ("stacked").
struct Form {
    float x0 = 0, labelW = 0;
    bool  stacked = false;

    Form(std::initializer_list<const char*> labels)
    {
        const ImGuiStyle& st = ImGui::GetStyle();
        float w = 0;
        for (const char* l : labels) w = std::max(w, ImGui::CalcTextSize(l).x);
        x0 = ImGui::GetCursorPosX();
        labelW = w + ImGui::CalcTextSize(" (?)").x + 2 * st.ItemSpacing.x;
        stacked = ImGui::GetContentRegionAvail().x < labelW + em() * 24.0f;
    }
    void label(const char* text, const char* help = nullptr) const
    {
        if (!stacked) ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(text);
        if (help) { ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x); helpMark(help); }
        if (!stacked) ImGui::SameLine(x0 + labelW);
    }
    // A second line that belongs to the field above it.
    void under() const { if (!stacked) ImGui::SetCursorPosX(x0 + labelW); }
};

// A tick box whose label wraps instead of being cut at a narrow width.
bool wrappedCheckbox(const char* id, const std::string& label, bool* value)
{
    bool changed = ImGui::Checkbox(id, value);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(label.c_str());
    ImGui::PopTextWrapPos();
    // The words tick the box too, as a plain Checkbox's label does.
    if (ImGui::IsItemClicked()) { *value = !*value; changed = true; }
    return changed;
}

// The next item on the same line if it fits there, else on the next one.
void flow(const char* nextLabel)
{
    const ImGuiStyle& st = ImGui::GetStyle();
    const float w = ImGui::CalcTextSize(nextLabel).x + ImGui::GetFrameHeight() + st.ItemInnerSpacing.x;
    ImGui::SameLine(0.0f, em() * 1.2f);
    if (ImGui::GetContentRegionAvail().x < w) ImGui::NewLine();
}

// A bullet whose text wraps.
void bullet(const std::string& text)
{
    ImGui::Bullet();
    ImGui::SameLine();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
}

// "1 min 40 s", "45 s".
std::string duration(double seconds)
{
    const int s = static_cast<int>(std::lround(std::max(0.0, seconds)));
    return s >= 60 ? std::to_string(s / 60) + " min " + std::to_string(s % 60) + " s" : std::to_string(s) + " s";
}

// One of this computer's sound devices: the system's default first ("" as
// saved), then each by the name the system gives it.
void deviceCombo(const char* id, const std::vector<AudioEndpoint>& list, std::string& chosen)
{
    std::string fallback = "System default";
    bool listed = chosen.empty();
    for (const AudioEndpoint& e : list) {
        if (e.isDefault) fallback += " (" + e.name + ")";
        listed = listed || e.name == chosen;
    }
    const std::string shown = chosen.empty() ? fallback : listed ? chosen : chosen + "  (not connected)";
    if (!ImGui::BeginCombo(id, shown.c_str())) return;
    if (ImGui::Selectable(fallback.c_str(), chosen.empty())) chosen.clear();
    for (const AudioEndpoint& e : list)
        if (ImGui::Selectable(e.name.c_str(), e.name == chosen)) chosen = e.name;
    ImGui::EndCombo();
}

void section(const char* number, const char* title)
{
    ImGui::Spacing();
    ImGui::SeparatorText((std::string(number) + "   " + title).c_str());
}

// One numbered step: the number in the accent colour, the text wrapped
// beside it. What follows the step is drawn by the caller, indented by
// stepIndent() to stay under the text.
float stepIndent() { return em() * 1.7f; }

void step(int n, const std::string& text)
{
    const float x = ImGui::GetCursorPosX();
    ImGui::TextColored(colour(palette().accent), "%d.", n);
    ImGui::SameLine(x + stepIndent());
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
}

// What to type on the Apple II: each line in the fixed-pitch font with what
// it is beside it, in a frame, and a button that copies the lines.
void keysBox(const char* id, const std::vector<std::pair<std::string, std::string>>& rows,
             const std::string& clipboard)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    if (ImGui::BeginChild(id, ImVec2(0, 0),
                          ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding |
                              ImGuiChildFlags_Borders)) {
        if (ImGui::BeginTable("keys", 2, ImGuiTableFlags_SizingFixedFit)) {
            ImGui::TableSetupColumn("type", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch);
            for (const auto& row : rows) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                { ScopedMonoFont mono; ImGui::TextUnformatted(row.first.c_str()); }
                ImGui::TableNextColumn();
                dim(row.second);
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    if (ImGui::SmallButton((std::string(rows.size() == 1 ? "Copy this line##" : "Copy these lines##") + id).c_str()))
        ImGui::SetClipboardText(clipboard.c_str());
    tip("Copies the lines as text, to paste into a note or a message. They still have to be "
        "typed on the Apple II's own keyboard.");
}

std::string capitalised(std::string text)
{
    if (!text.empty()) text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    return text;
}

// [C] ADTPro's client @ 3580637b, prodos/serial/serconfigpro.asm: BAUD RATE
// offers 19200 and 115200, nothing else.
const char* const kHelpSpeed =
    "How fast the two machines talk, in bits per second (baud). It must be the BAUD RATE set "
    "in ADTPro on the Apple II (press G there). ADTPro offers 115200, the fastest, and 19200: "
    "choose 19200 if transfers fail. The other speeds are for other programs.";
const char* const kHelpOpen =
    "ADTPro has no password: whoever can reach the server can read and write the disk folder "
    "and the files of step 2 while it runs. So POM2 answers this computer only, unless you "
    "choose otherwise.";
const char* const kHelpVsDrive =
    "ADTPro's VSDrive: a file on this computer behaves as a disk drive of the Apple II, over "
    "the cable. The Apple II reads and writes the file as if it were a disk. ProDOS volumes "
    "only (.po, .hdv, .2mg).";
const char* const kHelpSpeediboot =
    "ADTPro's Speediboot: the Apple II is given a small program through its serial port, "
    "which then loads ProDOS and ADTPro over the cable. Nothing is needed on the Apple II's "
    "side but the cable.";

} // namespace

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
        std::vector<std::string> names;
        std::size_t seen = 0;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (++seen > kFolderScanBound) { f.truncated = true; break; }
            if (isDiskImage(it->path())) names.push_back(utf8(it->path().filename()));
        }
        std::sort(names.begin(), names.end());
        f.images = names.size();
        if (names.size() > kNamesShown) names.resize(kNamesShown);
        f.firstNames = std::move(names);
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
    if (!shown_ || !atPointer) return false;
    return x >= x0_ && x < x1_ && y >= y0_ && y < y1_;
}

bool AdtProServerPanel::offerVolume(const std::string& path)
{
    if (anyServing_ || host_.state() == AdtHost::State::Serving || !isVolume(path)) return false;
    const size_t drive = volume_[0].empty() ? 0 : volume_[1].empty() ? 1 : 0;
    volume_[drive] = path;
    dropNote_.clear();
    return true;
}

void AdtProServerPanel::noteDropRefused(const std::string& path)
{
    const std::string name = fileName(path);
    if (anyServing_ || host_.state() == AdtHost::State::Serving)
        dropNote_ = name + " was not taken: stop the server (step 3) to change the files used as drives.";
    else
        dropNote_ = name + " was not taken: only a .po, .hdv or .2mg file can be a drive of the Apple II. "
                    "To send another kind of disk image to the Apple II, put it in the disk folder above.";
    dropNoteAt_ = ImGui::GetTime();
}

namespace {
std::vector<std::string>& pendingMachineNotices()
{
    static std::vector<std::string> notices;   // UI thread only
    return notices;
}
} // namespace

void AdtProServerPanel::postMachineNotice(const std::string& text)
{
    pendingMachineNotices().push_back(text);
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
        l.log = host_.log();
        if (l.state != AdtHost::State::Idle || !l.log.empty()) { l.status = host_.status(); l.haveStatus = true; }
        if (host_.transport() == AdtHost::Transport::Udp) l.udp = host_.udpStatus();
        if (host_.transport() == AdtHost::Transport::Audio) l.audio = host_.audioStatus();
        return l;
    }
    // What happened while no window looked (a restart at launch that failed).
    if (auto& pending = pendingMachineNotices(); !pending.empty()) {
        for (const std::string& text : pending) {
            if (machineLog_.size() >= kMachineLogMax) machineLog_.erase(machineLog_.begin());
            machineLog_.push_back(text);
        }
        machineError_ = pending.back();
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
    } else if (!machineError_.empty()) {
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
    // One image, one writer: a file ANOTHER running server holds is not
    // given to this one (the servers' own claims say the same, later and in
    // their words — AdtVolumeClaim.h).
    const auto same = [](const std::string& a, const std::string& b) {
        return !a.empty() && !b.empty() && fsPath(a).lexically_normal() == fsPath(b).lexically_normal();
    };
    for (const std::string& mine : volume_)
        for (const Held& h : held_)
            if (same(mine, h.path))
                return fileName(mine) + " is being served to " + h.who + ". Stop that server first, or "
                       "choose another file in step 2.";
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
#endif
}

void AdtProServerPanel::render(bool& open, Settings& settings, bool readOnly, AdtMachineAccess& machine)
{
    ImGui::SetNextWindowSize(ImVec2(em() * 44.0f, em() * 54.0f), ImGuiCond_FirstUseEver);
    shown_ = false;
    if (!ImGui::Begin("ADTPro Server###AdtProServer", &open)) { ImGui::End(); return; }
    // Where a dropped file lands (takesDrop): read now, used between frames.
    shown_ = true;
    const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
    x0_ = at.x; y0_ = at.y; x1_ = at.x + size.x; y1_ = at.y + size.y;

    const std::vector<AdtMachinePort> ports = machine.ports();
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
    const Live live = gather(machine, port);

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
    const bool changed = live.state != lastState_ || live.status.transfers != factsTransfers_ ||
                         ImGui::IsWindowAppearing();
    lastState_ = live.state;
    factsTransfers_ = live.status.transfers;
    if (changed || !pathEdited_) refreshDiskFacts(changed);

    wrapped(colour(palette().text),
            "Copy disks between an Apple II and this computer over a cable, using the ADTPro "
            "program on the Apple II. Follow the steps from top to bottom.");
    dim("Not yet tried on a real Apple II, whatever the cable: this server passes POM2's own "
        "tests against the ADTPro program, and nobody has confirmed it on real hardware so far.");
#ifdef __EMSCRIPTEN__
    wrapped(colour(palette().warn),
            "Not available in the browser: a web page has no serial port, no network socket and "
            "no sound input, and the server cannot run there. Use the desktop version of POM2.");
#endif

    drawConnection(machine, ports, live.busy());
    drawDisks(live.busy());
    drawStartStop(settings, readOnly, machine, port, live);
    drawOnTheApple(machine, port, live);
    drawEvents(live);
    ImGui::End();
}

// ── 1  Connection ──────────────────────────────────────────────────────────

void AdtProServerPanel::drawConnection(AdtMachineAccess& machine, const std::vector<AdtMachinePort>& ports,
                                       bool busy)
{
    section("1", "Connection");
    const bool realBusy = !preview_ && host_.state() == AdtHost::State::Serving;

    // The cable: three, each with its own few settings below. It cannot
    // change under a running server.
    ImGui::TextUnformatted("Cable");
    ImGui::Indent();
    ImGui::BeginDisabled(busy);
    if (ImGui::RadioButton("Serial cable", cable_ == Cable::Serial)) cable_ = Cable::Serial;
    ImGui::EndDisabled();
    tip(busy ? "Stop the server (step 3) to change the cable."
             : "A serial cable between the Apple II's serial card (or a //c's serial port) and "
               "this computer, usually through a USB-to-serial adapter. The fastest and the "
               "simplest.");
    flow("Ethernet (network)");
    ImGui::BeginDisabled(busy);
    if (ImGui::RadioButton("Ethernet (network)", cable_ == Cable::Ethernet)) cable_ = Cable::Ethernet;
    ImGui::EndDisabled();
    tip(busy ? "Stop the server (step 3) to change the cable."
             : "Through the network, for an Apple II with an Uthernet network card.");
    flow("Cassette (audio cables)");
    ImGui::BeginDisabled(busy);
    if (ImGui::RadioButton("Cassette (audio cables)", cable_ == Cable::Cassette)) cable_ = Cable::Cassette;
    ImGui::EndDisabled();
    tip(busy ? "Stop the server (step 3) to change the cable."
             : "Two ordinary audio cables between the Apple II's cassette sockets and this "
               "computer's sound sockets. Slow, but it needs no card in the Apple II (not for "
               "a //c or a IIgs: they have no cassette sockets).");
    ImGui::Unindent();

    // Which Apple II. The choice can change while one side serves: the other
    // side's server goes on, and its controls come back when it is chosen
    // again.
    ImGui::Spacing();
    ImGui::TextUnformatted("Apple II");
    ImGui::Indent();
    if (ImGui::RadioButton("A real Apple II", target_ == Target::Real)) target_ = Target::Real;
    if (realBusy) { ImGui::SameLine(); ImGui::TextColored(colour(palette().ok), "(running)"); }
    if (ImGui::RadioButton("The Apple II inside POM2", target_ == Target::Machine))
        target_ = Target::Machine;
    tip("To try ADTPro without any hardware: the emulated Apple II talks to this server "
        "through its emulated serial card, network card or cassette sockets.");
    if (machineServing_) { ImGui::SameLine(); ImGui::TextColored(colour(palette().ok), "(running)"); }
    ImGui::Unindent();
    ImGui::Spacing();

    if (busy) dim("Stop the server (step 3) to change these settings.");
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
            ". The Apple II needs the Ethernet version of ADTPro (step 4).");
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
// Apple II it is (for step 4's instructions).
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

    form.label("My Apple II", "Only used to show the right instructions in step 4.");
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
                   "show the right instructions in step 4.");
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

    if (ImGui::TreeNode("Advanced settings")) {
        const Form more{"Start-up speed", "Port name"};
        more.label("Start-up speed",
                   "The speed used only while an Apple II with no disk is being started "
                   "(Speediboot, step 4). 9600 is ADTPro's own; the number to type on the "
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
        "the Ethernet version of ADTPro (step 4).");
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

// A real Apple II on two audio cables: which cable goes where, this
// computer's two sound devices, how loud.
void AdtProServerPanel::drawRealCassette()
{
    if (!soundListed_) refreshSound();
    dim("For an Apple II, II+ or //e (a //c and a IIgs have no cassette sockets). Two audio "
        "cables with 3.5 mm plugs:");
    bullet("this computer's headphone or line OUT  to  the Apple II's CASSETTE IN socket");
    bullet("the Apple II's CASSETTE OUT socket  to  this computer's microphone or line IN");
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
    dim("The first time, the system may ask whether POM2 may use the microphone: allow it. What "
        "is heard from the Apple II is shown in step 3 while the server runs.");
    dim("While POM2 plays to the real Apple II, the sound of the Apple II inside POM2 is switched "
        "off (it could go down the same cable), and comes back when the playing ends. Other "
        "programs of this computer are not: keep them quiet meanwhile.");
}

// ── 2  Disks on this computer ──────────────────────────────────────────────

void AdtProServerPanel::drawDisks(bool busy)
{
    section("2", "Disks on this computer");
    const float browse = browseWidth();
    pathEdited_ = false;
    if (busy) dim("Stop the server (step 3) to change these settings.");
    ImGui::BeginDisabled(busy);

    // While the server runs these are ITS folder and files, greyed; the
    // drafts are left alone for when it stops.
    std::string& folder = busy ? shownFolder_ : folder_;
    std::array<std::string, 2>& volume = busy ? shownVolume_ : volume_;
    std::array<bool, 2>& protect = busy ? shownReadOnly_ : readOnly_;

    const Form form{"Disk folder", "Drive 1", "Drive 2"};
    form.label("Disk folder",
               "The folder of this computer where disks are kept as files (disk images). A "
               "disk copied from the Apple II arrives here; the Apple II chooses from here "
               "the disk it wants to receive. It never sees anything outside this folder.");
    ImGui::PushID("folder");
    fillWidth(browse);
    filePathInput("##folder", folder);
    pathEdited_ = pathEdited_ || ImGui::IsItemActive();
    if (!folder.empty() && !ImGui::IsItemActive()) tip(folder.c_str());
    browseFolderPath("Choose the folder where disks are kept", folder);
    ImGui::PopID();
    form.under();
    if (folder.empty()) {
        wrapped(colour(palette().warn), "No folder chosen: disks cannot be copied either way.");
    } else if (!facts_.folderExists) {
        wrapped(colour(palette().warn), "This folder does not exist. Choose another one.");
    } else if (facts_.images == 0) {
        dim(facts_.truncated ? "A very large folder; no disk image among its first files."
                             : "No disk image here yet. Disks copied from the Apple II will arrive here.");
    } else {
        std::string text = std::to_string(facts_.images) + (facts_.truncated ? "+" : "") +
                           (facts_.images == 1 ? " disk image: " : " disk images: ");
        for (std::size_t i = 0; i < facts_.firstNames.size(); ++i)
            text += (i ? ", " : "") + facts_.firstNames[i];
        if (facts_.images > facts_.firstNames.size())
            text += " and " + std::to_string(facts_.images - facts_.firstNames.size()) + " more";
        dim(text);
    }

    ImGui::Spacing();
    ImGui::TextUnformatted("Files used as Apple II drives - optional");
    ImGui::SameLine();
    helpMark(kHelpVsDrive);
    const float clear = buttonWidth("Clear");
    for (std::size_t d = 0; d < 2; ++d) {
        ImGui::PushID(static_cast<int>(d));
        form.label(d == 0 ? "Drive 1" : "Drive 2");
        fillWidth(browse + clear);
        filePathInput("##volume", volume[d]);
        pathEdited_ = pathEdited_ || ImGui::IsItemActive();
        if (!volume[d].empty() && !ImGui::IsItemActive()) tip(volume[d].c_str());
        browseFilePath(false, d == 0 ? "Choose the file used as drive 1" : "Choose the file used as drive 2",
                       "po,hdv,2mg", volume[d]);
        ImGui::SameLine();
        ImGui::BeginDisabled(volume[d].empty());
        if (ImGui::Button("Clear")) volume[d].clear();
        ImGui::EndDisabled();
        tip("Use no file for this drive.");
        if (!volume[d].empty()) {
            form.under();
            // A file this computer write-protects is served protected
            // whatever the tick: shown ticked, and why it cannot be unticked.
            const bool locked = facts_.volumeLocked[d];
            bool ticked = protect[d] || locked;
            ImGui::BeginDisabled(locked);
            if (wrappedCheckbox("##protect",
                                "Protect " + fileName(volume[d]) + ": the Apple II can read it, not change it",
                                &ticked) && !locked)
                protect[d] = ticked;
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
            } else if (fileName(volume[d]).find(".guest-") != std::string::npos) {
                form.under();
                wrapped(colour(palette().warn),
                        "This is a copy POM2 made: the file first chosen was changed, write-protected "
                        "or removed by another program while it was served, so it was left as it was "
                        "and what the Apple II writes goes here. Recent events (below) has the line.");
            }
        }
        ImGui::PopID();
    }
    if (volume[0].empty() && volume[1].empty())
        dim("Leave these empty if you only want to copy disks. A .po, .hdv or .2mg file can "
            "also be dropped on this window.");
    // A file dropped here and not taken: why, for half a minute.
    if (!dropNote_.empty()) {
        if (ImGui::GetTime() - dropNoteAt_ > 30.0) dropNote_.clear();
        else wrapped(colour(palette().warn), dropNote_);
    }
    ImGui::EndDisabled();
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
        started = machine.start(port->slot, engineConfig(), machineError_);
        where = "the " + portLabel(*port);
    } else if (cable_ == Cable::Ethernet) {
        started = machine.startEthernet(machineNetSlot_, engineConfig(), machineError_);
        where = "the network card in slot " + std::to_string(machineNetSlot_);
    } else {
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

void AdtProServerPanel::drawStartStop(Settings& settings, bool readOnly, AdtMachineAccess& machine,
                                      const AdtMachinePort* port, const Live& live)
{
    section("3", "Start the server");
    const Palette& pal = palette();
    const bool busy = live.busy();
    const std::string blocked = busy ? std::string() : whyNotReady(machine, port);

    const ImVec4 base = colour(busy ? pal.danger : pal.ok);
    const auto shade = [&](float k) { return ImVec4(base.x * k, base.y * k, base.z * k, 1.0f); };
    ImGui::PushStyleColor(ImGuiCol_Button, shade(0.42f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, shade(0.55f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, shade(0.68f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
    const ImVec2 big(ImGui::GetContentRegionAvail().x, ImGui::GetFrameHeight() * 1.9f);
    bool startClicked = false, stopClicked = false;
    if (busy) {
        stopClicked = ImGui::Button("Stop the server", big);
    } else {
        ImGui::BeginDisabled(!blocked.empty());
        startClicked = ImGui::Button("Start the server", big);
        ImGui::EndDisabled();
    }
    ImGui::PopStyleColor(4);
    if (!blocked.empty()) tip(("Not ready yet. " + blocked).c_str());
    if (stopClicked && !preview_) stopServer(machine, port);
    if (startClicked && !preview_ && startServer(machine, port) && !readOnly) saveChoices(settings, port);

    // The state, in words and colour; under it what to do next.
    ImU32 dot = pal.ledOff;
    std::string head, hint;
    const bool moving = busy && live.status.total > 0;
    switch (live.state) {
    case AdtHost::State::Serving:
        head = live.haveStatus && !live.status.activity.empty() ? live.status.activity : "Running";
        dot = moving ? pal.ok : pal.info;
        if (!moving && cable_ == Cable::Serial) {
            const std::string where = target_ == Target::Real ? port_ : port ? portLabel(*port) : std::string();
            hint = "The server is listening on " + (where.empty() ? std::string("the serial port") : where) +
                   ". Now go to the Apple II: step 4.";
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
        hint = blocked.empty() ? "Press Start, then go to the Apple II: step 4." : blocked;
        dot = blocked.empty() ? pal.ledOff : pal.warn;
        break;
    }
    ImGui::Spacing();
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
        ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, 0), overlay);
    }
    if (!hint.empty()) wrapped(colour(pal.text), hint);
    if (busy) drawCableStatus(machine, live);
    if (busy && live.haveStatus && live.status.transfers > 0)
        dim(std::to_string(live.status.transfers) +
            (live.status.transfers == 1 ? " disk copied since Start." : " disks copied since Start."));
}

// Under the state, while the server runs on Ethernet or on the cassette:
// who called, what is heard, what is playing — and what to tell ADTPro.
void AdtProServerPanel::drawCableStatus(AdtMachineAccess& machine, const Live& live)
{
    (void)machine;
    const Palette& pal = palette();
    if (cable_ == Cable::Serial) return;
    if (cable_ == Cable::Ethernet) {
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
        return;
    }
    // Cassette.
    const bool playing = target_ == Target::Real ? live.audio.playing : live.link.sending;
    if (target_ == Target::Real) {
        const AdtAudioLink::Status& a = live.audio;
        if (!a.open) { dim("Opening the sound devices..."); return; }
        dim("Playing through \"" + a.output + "\", listening on \"" + a.input + "\".");
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Heard from the Apple II");
        ImGui::SameLine();
        ImGui::ProgressBar(std::clamp(a.level, 0.0f, 1.0f), ImVec2(-FLT_MIN, 0), "");
        tip("The level of the sound coming in from the Apple II's CASSETTE OUT socket, now.");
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
        } else if (!a.playing) {
            dim("Nothing heard at the moment. That is normal: the Apple II is silent until it "
                "sends something.");
        }
        if (a.checksumErrors > 0)
            wrapped(colour(pal.warn),
                    std::to_string(a.checksumErrors) + " message(s) from the Apple II arrived damaged. "
                    "Check the cable from CASSETTE OUT, and this computer's input level.");
    }
    if (playing && !playTitle_.empty()) {
        playSeen_ = true;
        if (target_ == Target::Real && playTotal_ > 0.0) {
            const double left = std::clamp(live.audio.playSeconds, 0.0, playTotal_);
            wrapped(colour(pal.text), "Playing " + playTitle_ + " to the Apple II: " + duration(left) + " left.");
            const float cancel = buttonWidth("Cancel");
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
                        "listens: type the line of step 4 there and press Return.");
            else
                wrapped(colour(pal.text),
                        "The Apple II in POM2 is reading " + playTitle_ + ": " + duration(left) +
                        " of its own time left.");
            const float cancel = buttonWidth("Cancel");
            ImGui::ProgressBar(total > 0.0 ? static_cast<float>(1.0 - left / total) : 0.0f,
                               ImVec2(std::max(em() * 6.0f, ImGui::GetContentRegionAvail().x - cancel), 0), "");
            ImGui::SameLine();
            if (ImGui::Button("Cancel") && !preview_) { machine.cancelCassette(); playTitle_.clear(); }
            tip("Stop sending. On the Apple II, press Ctrl-Reset to get the prompt back.");
        }
    } else if (playSeen_) {
        // It ended (or was cancelled): the line goes.
        playSeen_ = false;
        playTitle_.clear();
    }
}

// ── 4  On the Apple II ─────────────────────────────────────────────────────

void AdtProServerPanel::drawOnTheApple(AdtMachineAccess& machine, const AdtMachinePort* port,
                                       const Live& live)
{
    section("4", "On the Apple II");
    dim("What to do on the Apple II once the server is started. Click a line to open it.");
    if (ImGui::CollapsingHeader("Start an Apple II that has no ADTPro disk", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (cable_ == Cable::Serial) {
            drawSpeediboot(machine, port, live.busy());
        } else if (cable_ == Cable::Cassette) {
            drawTapeBoot(machine, live);
        } else {
            // [D] ADTPro @ 3580637b: UDPTransport.supportsBootstrap is false.
            wrapped(colour(palette().text),
                    "ADTPro cannot be sent to an Apple II through the network: the Apple II has "
                    "to run the Ethernet version of ADTPro first.");
            bullet("With an ADTPro disk: start it and press E (ETHERNET) at its first question.");
            bullet("With no disk: choose the serial or the cassette cable in step 1 once, and send "
                   "ADTPro that way. The cassette cable can send the Ethernet version itself.");
        }
    }
    if (ImGui::CollapsingHeader("Copy a disk from the Apple II to this computer")) drawCopySteps(port, true);
    if (ImGui::CollapsingHeader("Copy a disk from this computer to the Apple II")) drawCopySteps(port, false);
    if (ImGui::CollapsingHeader("Use files of this computer as Apple II drives")) drawDriveSteps(live.busy());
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
        if (ImGui::Button(label.c_str()) && !preview_) {
            playError_.clear();
            const bool sent = onMachine ? machine.playCassette(f.file.bytes, playError_)
                                        : host_.sendAudioBootstrap(which, playError_);
            if (sent) { playTitle_ = f.file.title; playTotal_ = f.seconds; playSeen_ = false; }
        }
        ImGui::EndDisabled();
        tip(!serving ? "Start the server first (step 3)."
            : playing ? "Something is being played already: wait for it to end, or cancel it in step 3."
                      : "Plays it to the Apple II. Step 3 shows the progress.");
    };

    step(1, serving ? "The server is started (step 3)." : "Start the server (step 3).");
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
            "type CALL -151 again, and do this step again (click Cancel in step 3 first if the "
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
    step(1, serving ? "The server is started (step 3)." : "Start the server (step 3).");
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
    if (ImGui::Button("Send the start-up program")) {
        speedibootError_.clear();
        if (preview_) { /* the probe: nothing is sent */ }
        else if (target_ == Target::Real) host_.startLoader(speedibootError_);
        else if (AdtEngine* e = port ? machine.engine(port->slot) : nullptr) e->startLoader(speedibootError_);
        else speedibootError_ = "Start the server first.";
    }
    ImGui::EndDisabled();
    tip(serving ? "Types ADTPro's small loader into the Apple II through the cable (Speediboot)."
                : "Start the server first (step 3).");
    if (!speedibootError_.empty()) wrapped(colour(pal.danger), speedibootError_);
    ImGui::Unindent(stepIndent());
    step(5, "Wait. Lines of numbers scroll on the Apple II, then ProDOS and ADTPro load by "
            "themselves and ADTPro's menu appears.");
    ImGui::Indent(stepIndent());
    dim("If nothing happens: press Return a few times on the Apple II, do step 3 again, then "
        "step 4.");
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
                " and press " + key + " at its first question - or start it with no disk, as described above.");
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
                               : "this computer's address (step 3 says which)") +
                    ", then accept the screen with Return.");
    } else {
        step(2, "Nothing to set in ADTPro: its cassette version uses the cassette sockets. Each "
                "exchange takes a few seconds: this cable is slow.");
    }
    if (toComputer) {
        step(3, "Put the disk to copy in the Apple II's drive and press S (SEND) in ADTPro.");
        step(4, "Choose the drive and give the file a name (FILENAME:). The disk arrives as a file "
                "in the disk folder of step 2, and step 3 shows the progress.");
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
    step(1, "Choose the file of each drive in step 2 (the server must be stopped), then start "
            "the server.");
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
