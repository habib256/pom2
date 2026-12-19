// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct ImFont;

namespace pom2 {
struct DiskFileImport;

// All hooks run on the UI thread. The host owns the emulator, settings,
// graphics backend and native dialogs. Empty hooks allow a catalog browser.
struct DiskCommanderHost {
    using Bytes = std::vector<uint8_t>;
    struct MountedDisk { std::string location, path; };
    using ListMountedDisks = std::function<std::vector<MountedDisk>()>;
    using Commit = std::function<bool(const DiskFileImport&, bool replace, std::string& error)>;
    using PlayTune = std::function<bool(const Bytes&, const std::string& name, std::string& error)>;
    ListMountedDisks listMounted;
    Commit commit; // The host checks mounted drives before publishing staged writes.
    PlayTune playTune;
    std::function<std::string(const std::string& path)> captureReview;

    enum class Action { Compare, Load, Run, Paint, Sprite, Debug };
    std::function<bool(Action, uint16_t, const Bytes&, std::string&)> programAction;
    std::function<bool(const std::string&, const std::string&, std::string&)> runCommand;
    std::function<Bytes(uint16_t, std::size_t)> readMain;
    std::function<std::string(int)> readFavorite;
    std::function<void(int, const std::string&)> saveFavorite;

    enum class Choice { Selected, Cancelled, Unavailable };
    enum class Dialog { Open, Save, Folder };
    std::function<Choice(Dialog, const std::string& title, const std::string& directory,
                         const std::string& name, std::string& path)> choose;
    std::function<bool()> beginUpload;
    std::function<ImFont*()> monoFont;

    // Image IDs belong to this host. Upload may update the existing ID in place.
    std::function<int()> maxTextureSide;
    std::function<uint64_t(uint64_t, const uint32_t*, int, int, bool smooth)> upload;
    std::function<void(uint64_t)> release;

    Choice pick(Dialog kind, const std::string& title, const std::string& directory,
                const std::string& name, std::string& path) const {
        return choose ? choose(kind,title,directory,name,path) : Choice::Unavailable;
    }
};

class DiskCommander_ImGui {
public:
    explicit DiskCommander_ImGui(DiskCommanderHost host = {});
    ~DiskCommander_ImGui();
    DiskCommander_ImGui(const DiskCommander_ImGui&) = delete;
    DiskCommander_ImGui& operator=(const DiskCommander_ImGui&) = delete;

    // An empty path reopens the existing panels or starts with the host's drives.
    void open(const std::string& path = {});
    void render();
    bool hasFocus() const;
    bool isOpen() const;
#ifdef __EMSCRIPTEN__
    void receiveImport(std::string path, std::string error);
#endif
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace pom2
