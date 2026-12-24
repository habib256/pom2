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

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pom2::kiosk {

// The platform adapter combines keyboard edges and mapped gamepad levels.
struct Input {
    bool start = false, select = false, confirm = false, cancel = false;
    bool left = false, right = false, up = false, down = false;
    bool pageUp = false, pageDown = false;
    bool upHeld = false, downHeld = false, leftHeld = false, rightHeld = false;
    bool pageUpHeld = false, pageDownHeld = false;
};

enum class Media { Unsupported, Swap, Boot };
enum class Command { None, Leave, Quit };

// Borrowed for one update. No device or window pointer survives a slot rebuild.
struct Host {
    virtual ~Host() = default;
    virtual bool running() const = 0;
    virtual void ensureStopped() = 0;
    virtual void resume() = 0;
    virtual void restart(int slot) = 0;
    virtual void sendKey(std::uint8_t ascii) = 0;
    // nullopt means no swap drive, an empty path means an empty drive.
    virtual std::optional<std::string> mountedDisk() const = 0;
    virtual Media classify(const std::string& path) const = 0;
    virtual bool swap(const std::string& path, std::string& error) = 0;
    virtual bool boot(const std::string& path, std::string& error) = 0;
    /// `failed` is set when a list exists but could not be read: the menu then
    /// saves nothing over it.
    virtual std::vector<std::string> loadFolders(bool& failed) const = 0;
    virtual void saveFolders(const std::vector<std::string>& folders) = 0;
};

class Kiosk {
public:
    void startSession(bool enabled) { active_ = launched_ = enabled; }
    bool active() const { return active_; }
    bool settingsReadOnly() const { return active_ || launched_; }
    void setActive(bool enabled, Host& host);
    void rememberBoot(const std::string& path, int slot);

    bool open() const { return open_; }
    bool keyboard() const { return open_ && page_ == Page::Keys; }
    void close(Host& host);
    Command update(Host& host, const Input& input, double now);
    void draw() const;

    // Shared with the disk-swap overlay. A mapped confirm/cancel must not
    // become a game button on the first frame back. Raw pads keep their fire.
    template<class Held>
    bool suppressPad(bool overlay, bool mapped, Held anyHeld)
    {
        if (wasOpen_ && !overlay && mapped) swallow_ = true;
        wasOpen_ = overlay;
        if (swallow_ && !anyHeld()) swallow_ = false;
        return overlay || swallow_;
    }

private:
    enum class Page { List, Keys, Quit, Browse, RomDirs };
    enum class Zone { Games, Actions };
    enum class Action { Restart, Keyboard, Folders, Leave, Quit, Count };

    bool active_ = false, launched_ = false;
    bool open_ = false, wasOpen_ = false, swallow_ = false;
    bool paused_ = false, resumeOnClose_ = false;
    bool navHeld_ = false;
    double nextStep_ = 0;
    Page page_ = Page::List;
    Zone zone_ = Zone::Games;
    int action_ = 0, key_ = 0, folder_ = 0, browse_ = 0;
    int disk_ = 0, bootSlot_ = 0;
    std::string status_, mountedPath_, bootPath_;
    struct Disk { std::string path, label; };
    std::vector<Disk> disks_;
    bool foldersLoaded_ = false;
    void saveFolders(Host& host);
    bool foldersKnown_ = true;   // false: the saved list exists and could not be read
    std::vector<std::string> folders_;
    std::string browseDir_;
    std::vector<std::string> subdirs_;
    enum class Place { Root, Home, Volume };
    struct Shortcut { std::string path, label; Place place; };
    std::vector<Shortcut> shortcuts_;

    void syncPause(Host& host, bool want);
    void openStart(Host& host);
    Command activate(Host& host);
    void injectKey(Host& host);
    void rescan(Host& host);
    void mountSelected(Host& host);
    void scanBrowse(const std::string& dir);
    void computeShortcuts();
};

} // namespace pom2::kiosk
