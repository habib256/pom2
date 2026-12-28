// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "MainWindow.h"

#include "Block512Backing.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "DiskInspectorDevices.h"
#include "diskcommander/DiskCommander_ImGui.h"
#include "diskcommander/DiskFileImport.h"
#include "BrowserFiles.h"
#include "NativeFileDialog.h"
#include "ToolGraphics.h"
#include "Pom2GL.h"
#include "Pom2Theme.h"
#include "EmulationController.h"
#include "ProgramLoad.h"
#include "Sony35Drive.h"
#include "Settings.h"
#include "Memory.h"
#include "hgrpaint/HgrPaintEditor.h"
#include "hgrsprite/HgrSpriteEditor.h"
#include "aykeys/AyKeysEditor.h"

#include "Sha256.h"
#include "Utf8Path.h"
#include <fstream>
#include <algorithm>
#include <memory>

namespace {

// A sidecar describes only the exact byte stream for which it was produced.
static std::string readCaptureReview(const std::string& path)
{
    std::ifstream report(pom2::fsPath(path + ".pom2-review"), std::ios::binary | std::ios::ate);
    if (!report) return "No capture report. Generate one with tools/review_capture.py.";
    if (report.tellg() > 2048) return "Invalid capture report.";
    report.seekg(0);
    std::string header, hash, boot, copy, fs, reference, oracle, extra;
    if (!std::getline(report, header) || header != "POM2-CAPTURE-1" ||
        !std::getline(report, hash) || !std::getline(report, boot) || !std::getline(report, copy) ||
        !std::getline(report, fs) || !std::getline(report, reference) || !std::getline(report, oracle) ||
        reference.rfind("Reference SHA-256: ", 0) != 0 || std::getline(report, extra)) return "Invalid capture report.";
    if ((boot != "Boot: matched-oracle" && boot != "Boot: oracle-missed" && boot != "Boot: untested") ||
        (copy != "Copy: matches-reference" && copy != "Copy: differs-from-reference" && copy != "Copy: no-reference") ||
        (fs != "Filesystem: raw-unassessed" && fs != "Filesystem: referenced-sectors-allocated" &&
         fs != "Filesystem: inconsistent" && fs != "Filesystem: unrecognized")) return "Invalid capture report.";
    std::ifstream file(pom2::fsPath(path), std::ios::binary | std::ios::ate);
    const auto length = file.tellg();
    if (length < 0 || length > 64 * 1024 * 1024) return "Capture report could not be checked.";
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), length) ||
        file.peek() != std::char_traits<char>::eof() || file.bad() || pom2::sha256Hex(bytes.data(), bytes.size()) != hash) return "Capture report no longer matches this image.";
    return boot + "\n" + copy + "\n" + fs + "\n" + reference + "\n" + oracle;
}

bool commitCatalogImport(EmulationController& controller, const pom2::DiskFileImport& pending,
                         bool replace, std::string& error)
{
    using pom2::Block512Backing;
    using pom2::inspector::Device;
    using pom2::inspector::devices;
    const auto& path = pending.imagePath;
    if (pom2::mediaFileServed(path) || pom2::mediaFileServedElsewhere(path)) {
        error = "Stop serving the disk before importing into it";
        return false;
    }

    std::vector<std::pair<int, std::string>> mounted;
    {
        auto state = controller.lockState();
        for (const auto& disk : devices(state, controller))
            if (disk.loaded()) mounted.emplace_back(disk.id, disk.path());
    }
    const auto match = std::find_if(mounted.begin(), mounted.end(), [&](const auto& disk) {
        return Block512Backing::sameFile(disk.second, path);
    });
    if (match == mounted.end()) {
        if (pom2::mediaFileIsMounted(path)) {
            error = "The disk is in use by another drive or POM2 process";
            return false;
        }
        return pending.commit(replace, error);
    }
    if (pending.place) {
        error = "Eject this disk before writing into one of its partitions";
        return false;
    }
    std::error_code ec;
    const auto selectedImage = std::filesystem::canonical(pom2::fsPath(path), ec);
    if (ec || std::filesystem::canonical(pom2::fsPath(match->second), ec) != selectedImage || ec) {
        error = "Open Disk Commander from the mounted drive to import through its image path";
        return false;
    }

    const auto findDrive = [&](const pom2::StateAccess& state) {
        for (const auto& disk : devices(state, controller))
            if (disk.id == match->first && disk.path() == match->second) return disk;
        return Device{};
    };
    pom2::MachineHold hold(controller);
    hold.engage();
    DiskIICard::ReloadRequest request;
    Device before;
    uint64_t mountId = 0;
    {
        auto state = controller.lockState();
        before = findDrive(state);
        if (before.card) {
            const auto& image = before.card->driveImage(before.drive);
            if (image.isWriteProtected() || image.isSurfaceBlank()) {
                error = "Use a formatted, writable disk";
                return false;
            }
            if (!before.card->beginReload(before.drive, request, error)) return false;
        } else if (before.blocks && before.blocks->canReloadCleanImage()) {
            mountId = before.blocks->mountId();
        } else if (before.image35 && before.image35->sessionReplaceable() &&
                   !before.image35->isSessionMedia() && !before.image35->isWriteProtected() &&
                   before.image35->path() == before.image35->persistedPath() &&
                   (!before.sony || !before.sony->isMotorOn())) {
            mountId = before.image35->mountId();
        } else {
            error = "Use an unlocked, file-backed disk and wait for its motor and pending writes to stop";
            return false;
        }
    }
    if (!pending.commit(replace, error)) return false;

    auto floppy = before.card ? std::make_unique<DiskImage>() : nullptr;
    if (floppy && !DiskIICard::prepareDisk(request.path, false, *floppy, error,
                                          request.forcedOrder ? &request.order : nullptr)) {
        error = "Image updated. Reinsert the image to see it in the drive. " + error;
        return true;
    }
    Block512Backing::PreparedImage blocks;
    auto bytes = before.card ? std::vector<uint8_t>{} : pending.image;
    if (before.blocks) {
        blocks.bytes = std::move(bytes);
        blocks.path = match->second;
        blocks.stamp = pom2::stampMediaFile(blocks.path, blocks.bytes.data(), blocks.bytes.size());
        blocks.valid = true;
    }
    auto state = controller.lockState();
    const auto drive = findDrive(state);
    bool reloaded = false;
    if (floppy && drive.card == before.card)
        reloaded = drive.card->finishReload(drive.drive, request, std::move(*floppy), error);
    if (drive.blocks && drive.blocks->mountId() == mountId)
        reloaded = drive.blocks->reloadCleanImage(std::move(blocks));
    if (drive.image35 && drive.image35->mountId() == mountId) {
        reloaded = drive.image35->reloadCleanImage(bytes);
        if (reloaded && drive.sony) drive.sony->notifyMediaChange();
    }
    if (reloaded) {
        controller.rewind().clear();
        controller.endInputJournalLocked("Disk Commander changed a mounted disk");
    } else {
        error = "Image updated. Reinsert the image to see it in the drive.";
    }
    return true;
}

} // namespace

// This adapter is the only place that knows the emulator, GL and mounted media.
// Construction only binds hooks, since the other editors may not exist yet.
std::unique_ptr<pom2::DiskCommander_ImGui> MainWindow::createDiskCommander()
{
    using Host = pom2::DiskCommanderHost;
    using Action = Host::Action;
    Host host;
    host.captureReview = readCaptureReview;
    host.monoFont = pom2::monoFont;
    host.maxTextureSide = [] {
        static const int limit = [] {
            GLint side = 0;
            glGetIntegerv(GL_MAX_TEXTURE_SIZE,&side);
            return side > 0 ? int(side) : 2048;
        }();
        return limit;
    };
    host.upload = [](uint64_t id, const uint32_t* pixels, int width, int height, bool smooth) {
        auto texture = static_cast<unsigned int>(id);
        pom2::toolgraphics::uploadRgba(texture,pixels,width,height,smooth,true);
        return uint64_t(texture);
    };
    host.release = [](uint64_t id) {
        const auto texture = static_cast<unsigned int>(id);
        glDeleteTextures(1,&texture);
    };
    host.choose = [](Host::Dialog kind, const std::string& title, const std::string& directory,
                     const std::string& name, std::string& path) {
        const auto result = kind == Host::Dialog::Folder
            ? pom2::nativeFolderDialog(title,directory,path)
            : pom2::nativeFileDialog(kind==Host::Dialog::Save,title,{},directory,name,path);
        if (result==pom2::FileDialogResult::Selected) return Host::Choice::Selected;
        if (result==pom2::FileDialogResult::Cancelled) return Host::Choice::Cancelled;
        return Host::Choice::Unavailable;
    };
#ifdef __EMSCRIPTEN__
    host.beginUpload = [] { return pom2::chooseBrowserFile(pom2::BrowserFileKind::DiskFile); };
#endif
    host.readFavorite = [this](int slot) {
        return settings->getString("commander_favorite_" + std::to_string(slot));
    };
    host.saveFavorite = [this](int slot, const std::string& path) {
        settings->setString("commander_favorite_" + std::to_string(slot),path);
    };
    host.readMain = [this](uint16_t address,size_t count) {
        std::vector<uint8_t> data;
        if (address>=0xc000 || count>size_t(0xc000-address)) return data;
        auto state=controller->lockState();
        for (size_t n=0;n<count;++n) data.push_back(state.memory().peekMainRam(uint16_t(address+n)));
        return data;
    };
    host.runCommand = [this](const std::string& path,const std::string& command,std::string& message) {
        auto state=controller->lockState();
        bool mounted=false;
        for (const auto& disk:pom2::inspector::devices(state,*controller))
            if (disk.loaded() && pom2::Block512Backing::sameFile(disk.path(),path)) mounted=true;
        if (!mounted || state.memory().pendingPasteSize()) {
            message="Mount the image and wait for an empty keyboard queue.";
            return false;
        }
        if (state.memory().pasteText(command+"\r")!=command.size()+1) {
            message="Keyboard queue incomplete"; return false;
        }
        message="Command queued for the Apple II";
        return true;
    };
    host.programAction = [this](Action mode, uint16_t address, const std::vector<uint8_t>& bytes,
                                       std::string& result) {
        if (mode == Action::Paint || mode == Action::Sprite) {
            if (bytes.size()!=8192 && bytes.size()!=16384) { result="Expected an 8K HGR or 16K AUX + MAIN page";return false; }
            hgrpaint::PaintClip clip;
            clip.sixteen=bytes.size()==16384;
            clip.w=clip.sixteen?140:280;
            clip.h=192;
            if (!clip.sixteen) hgrpaint::readHgrClip(bytes.data(),0,0,clip);
            else for (int y=0;y<clip.h;++y) for (int x=0;x<clip.w;++x)
                clip.idx.push_back(int8_t(hgrpaint::dhgrColorAt(bytes.data(),x,y)));
            if (mode == Action::Paint) {
                hgrPaintEditor->pasteSprite(std::move(clip),false);
                show(pom2::PanelId::HgrPaint)=true;
            } else {
                hgrSpriteEditor->editSelection(clip,false);
                show(pom2::PanelId::HgrSprite)=true;
            }
            return true;
        }
        if (bytes.empty() || address >= 0xc000 || bytes.size() > size_t(0xc000-address)) {
            result = "Choose a nonempty main RAM range below $C000";
            return false;
        }
        if (mode == Action::Compare) {
            auto state = controller->lockState();
            size_t differences = 0;
            for (size_t n=0; n<bytes.size(); ++n)
                differences += state.memory().peekMainRam(uint16_t(address+n)) != bytes[n];
            result = std::to_string(differences) + " different bytes in main RAM";
            return true;
        }
        pom2::ProgramImage program;
        program.bytes = bytes;
        program.address = address;
        pom2::MachineHold hold(*controller);
        hold.engage();
        if (!pom2::storeProgramImage(*controller,program,result)) return false;
        if (mode == Action::Debug) {
            if (!pom2::pointProgramAt(*controller,address)) {result="Loaded but could not set PC";return false;}
            hold.settle(false);
            show(pom2::PanelId::Debugger)=true;
        }
        if (mode == Action::Run) {
            if (!pom2::startProgramAt(*controller,address)) { result="Stored but could not start"; return false; }
            hold.handOver();
        }
        result = mode == Action::Run ? "Started" : "Loaded into main RAM";
        return true;
    };
    host.listMounted = [this] {
        std::vector<Host::MountedDisk> mounted;
        auto state = controller->lockState();
        for (const auto& disk : pom2::inspector::devices(state, *controller))
            if (disk.loaded()) mounted.push_back({disk.label, disk.path()});
        return mounted;
    };
    host.commit = [this](const auto& pending, bool replace, std::string& error) {
        return commitCatalogImport(*controller, pending, replace, error);
    };
    host.playTune = [this](const std::vector<uint8_t>& tune, const std::string& name, std::string& error) {
        // Tools > AY Keyboard plays it: opened, loaded, started.
        show(pom2::PanelId::AyKeys) = true;
        if (ayKeysEditor_->loadBytes(tune, name)) return true;
        error = ayKeysEditor_->status();
        return false;
    };
    return std::make_unique<pom2::DiskCommander_ImGui>(std::move(host));
}
