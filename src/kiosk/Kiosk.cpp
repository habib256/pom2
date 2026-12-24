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

#include "Kiosk.h"
#include "KioskNavigation.h"
#include "Utf8Path.h"

#include <algorithm>
#include <filesystem>
#include <string>

namespace pom2::kiosk {

void Kiosk::setActive(bool enabled, Host& host)
{
    if (!enabled) close(host);
    active_ = enabled;
}

void Kiosk::close(Host& host)
{
    open_ = false;
    navHeld_ = false;
    syncPause(host, false);
}

void Kiosk::openStart(Host& host)
{
    open_ = true;
    page_ = Page::List;
    zone_ = Zone::Games;
    action_ = 0;
    rescan(host);
}

Command Kiosk::activate(Host& host)
{
    if (zone_ == Zone::Games) {
        mountSelected(host);
        return Command::None;
    }
    switch (static_cast<Action>(action_)) {
    case Action::Restart:
        close(host);
        host.restart(bootSlot_);
        break;
    case Action::Keyboard:
        page_ = Page::Keys;
        key_ = 0;
        break;
    case Action::Folders:
        folder_ = 0;
        page_ = Page::RomDirs;
        break;
    case Action::Leave:
        close(host);
        return Command::Leave;
    case Action::Quit:
        page_ = Page::Quit;
        break;
    case Action::Count:
        break;
    }
    return Command::None;
}

void Kiosk::injectKey(Host& host)
{
    if (key_ < 0 || key_ >= pom2::kiosk::keyCount) return;
    // The band leaves the machine running, so the latch is read live by the
    // program. queueKey masks to 7 bits and sets the strobe like the hardware.
    host.sendKey(pom2::kiosk::keys[key_].ascii);
    status_ = std::string("Sent ") + pom2::kiosk::keys[key_].label;
}

void Kiosk::syncPause(Host& host, bool want)
{
    if (want) {
        // A rewind release can restart the worker while the menu is up.
        // Re-park it without losing ownership of the original pause.
        if (!paused_) resumeOnClose_ = host.running();
        host.ensureStopped();
    } else if (paused_ && resumeOnClose_) {
        host.resume();
    }
    paused_ = want;
}

// A list that could not be read is not replaced by what this run knows: the
// change holds until the quit (the folder page says so), and the file keeps
// the folders it has.
void Kiosk::saveFolders(Host& host)
{
    if (foldersKnown_) host.saveFolders(folders_);
}

Command Kiosk::update(Host& host, const Input& input, double now)
{
    if (!active_) return Command::None;
    if (!foldersLoaded_) {
        bool failed = false;
        folders_ = host.loadFolders(failed);
        foldersKnown_ = !failed;
        foldersLoaded_ = true;
    }
    Command command = Command::None;
    // ── SELECT: open/close the keyboard band directly, even mid-game ─────
    // (Back/Select toggles the live keyboard without pausing).
    if (input.select) {
        if (open_ && page_ == Page::Keys) {
            open_ = false;
        } else {
            open_ = true;
            page_ = Page::Keys;
            key_ = 0;
            status_.clear();
        }
    }

    // ── START: open/close the Start menu ────────────────────────────────
    if (input.start) {
        if (open_ && page_ != Page::Keys) open_ = false;
        else openStart(host);
    }

    if (!open_) {
        close(host);
        return Command::None;
    }
    syncPause(host, !keyboard());

    const bool navHeld = input.upHeld || input.downHeld || input.leftHeld ||
                         input.rightHeld || input.pageUpHeld || input.pageDownHeld;
    bool step = false;
    if (navHeld) {
        if (!navHeld_) { step = true; navHeld_ = true; nextStep_ = now + 0.40; }
        else if (now >= nextStep_) { step = true; nextStep_ = now + 0.15; }
    } else {
        navHeld_ = false;
    }
    // Resolve directional intents: a fresh keyboard edge OR a repeat `step`.
    const bool up = input.up || (step && input.upHeld);
    const bool down = input.down || (step && input.downHeld);
    const bool left = step && input.leftHeld;
    const bool right = step && input.rightHeld;
    const bool pgUp = input.pageUp || (step && input.pageUpHeld);
    const bool pgDn = input.pageDown || (step && input.pageDownHeld);

    const int vertical = down ? 1 : (up ? -1 : 0);
    switch (page_) {

    case Page::Quit:
        if (input.confirm) { command = Command::Quit; open_ = false; }
        if (input.cancel)  page_ = Page::List;
        break;

    case Page::Keys: {
        const int horizontal = (right || input.right) ? 1 : ((left || input.left) ? -1 : 0);
        key_ = pom2::kiosk::moveKey(key_, vertical, horizontal);
        if (input.confirm) injectKey(host);   // send key, band stays open
        if (input.cancel)  open_ = false;      // (B) close → resume game
        break;
    }

    case Page::RomDirs: {
        const int total = 1 + int(folders_.size());   // [0]=ADD, [1..]=folders
        folder_ = pom2::kiosk::moveSelection(folder_, total, vertical);
        if (input.confirm) {
            if (folder_ == 0) {                     // + ADD → browser
                namespace fs = std::filesystem;
                std::error_code ec;
                fs::path start = (!folders_.empty() &&
                                  fs::is_directory(pom2::fsPath(folders_.back()), ec))
                                     ? pom2::fsPath(folders_.back())
                                     : fs::current_path(ec);
                fs::path abs = fs::absolute(start, ec);
                browseDir_ = pom2::utf8((ec ? start : abs).lexically_normal());
                computeShortcuts();
                scanBrowse(browseDir_);
                page_ = Page::Browse;
            } else {                                        // remove this folder
                const int idx = folder_ - 1;
                if (idx >= 0 && idx < int(folders_.size()))
                    folders_.erase(folders_.begin() + idx);
                saveFolders(host);
                if (folder_ > int(folders_.size()))
                    folder_ = int(folders_.size());
            }
        }
        if (input.cancel) {
            page_ = Page::List;
            zone_ = Zone::Actions;
            rescan(host);   // pick up folders added/removed just now
        }
        break;
    }

    case Page::Browse: {
        const int nShort = int(shortcuts_.size());
        const int total  = 2 + nShort + int(subdirs_.size());
        browse_ = pom2::kiosk::moveSelection(browse_, total, vertical);
        if (input.confirm) {
            if (browse_ == 0) {                     // USE THIS FOLDER
                if (std::find(folders_.begin(), folders_.end(), browseDir_)
                        == folders_.end())
                    folders_.push_back(browseDir_);
                saveFolders(host);
                folder_ = 0;
                page_ = Page::RomDirs;
            } else {
                if (browse_ == 1) { // .. parent
                    const auto path = pom2::fsPath(browseDir_);
                    if (path.has_parent_path()) browseDir_ = pom2::utf8(path.parent_path());
                } else if (browse_ < 2 + nShort) {
                    browseDir_ = shortcuts_[browse_ - 2].path;
                } else {
                    browseDir_ = subdirs_[browse_ - 2 - nShort];
                }
                scanBrowse(browseDir_);
            }
        }
        if (input.cancel) page_ = Page::RomDirs;
        break;
    }

    case Page::List: {
        const int nd = int(disks_.size());
        // LEFT/RIGHT (edge) swaps focus between the GAMES and ACTIONS zones.
        if (input.left || input.right)
            zone_ = zone_ == Zone::Games ? Zone::Actions : Zone::Games;
        if (zone_ == Zone::Games) {
            constexpr int page = 10;
            const int delta = vertical ? vertical : (pgDn ? page : (pgUp ? -page : 0));
            disk_ = pom2::kiosk::moveSelection(disk_, nd, delta);
        } else {
            action_ = pom2::kiosk::moveSelection(action_, static_cast<int>(Action::Count), vertical);
        }
        if (input.confirm) command = activate(host);
        if (input.cancel)  open_ = false;               // (B) resume game
        break;
    }
    }

    // Activation can switch to live keys or release the pause for a boot
    // that then fails. Settle the resulting page before returning to the UI.
    const bool wantPause = open_ && !keyboard();
    if (!open_) navHeld_ = false;
    if (paused_ != wantPause) syncPause(host, wantPause);
    return command;
}

} // namespace pom2::kiosk
