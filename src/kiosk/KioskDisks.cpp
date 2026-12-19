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
#include "Utf8Path.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace pom2::kiosk {

void Kiosk::rememberBoot(const std::string& path, int slot)
{
    bootPath_ = path;
    bootSlot_ = slot;
}

void Kiosk::rescan(Host& host)
{
    disks_.clear();
    disk_ = 0;
    status_.clear();

    namespace fs = std::filesystem;
    std::error_code ec;

    const auto drive = host.mountedDisk();
    const std::string cur = drive.value_or("");

    std::vector<fs::path> dirs;
    auto addDir = [&](const fs::path& d) {
        if (d.empty() || !fs::is_directory(d, ec)) return;
        const fs::path norm = fs::weakly_canonical(d, ec);
        const fs::path key   = ec ? d : norm;
        for (const auto& e : dirs) if (e == key) return;   // dedup
        dirs.push_back(key);
    };
    // Absolute: `--kiosk foo.dsk` from the disk's own folder names none.
    for (const std::string& played : {cur, bootPath_})
        if (!played.empty()) addDir(fs::absolute(pom2::fsPath(played), ec).parent_path());
    for (const auto& d : folders_) addDir(pom2::fsPath(d));

    if (dirs.empty()) {
        status_ = drive ? "No disk folder to browse — add one via ROM folders"
                            : "No Disk II card in this config";
        return;
    }

    auto toLower = [](std::string s) {
        for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        return s;
    };
    auto commonPrefix = [](const std::string& a, const std::string& b) {
        const size_t n = std::min(a.size(), b.size());
        size_t i = 0;
        while (i < n && a[i] == b[i]) ++i;
        return i;
    };
    // A candidate is a "sibling" of the mounted disk when its stem shares a
    // long common prefix (≥6 chars, ≥half the shorter stem) — the same title's
    // other sides ("… (Side A)" ↔ "… (Side B)"), not every disk in the folder.
    const std::string curKey  = cur.empty() ? std::string{}
                                            : toLower(pom2::utf8(pom2::fsPath(cur).stem()));
    auto isSibling = [&](const fs::path& p) {
        if (curKey.empty()) return false;
        const std::string k = toLower(pom2::utf8(p.stem()));
        if (k == curKey) return true;
        const size_t pref   = commonPrefix(curKey, k);
        const size_t minLen = std::min(curKey.size(), k.size());
        return pref >= 6 && pref * 2 >= minLen;
    };

    // Accept every image the launcher can route — 5.25", 800K 3.5" and HDV —
    // not just floppies. A 5.25" disk is hot-swapped in place (flip-disk); a
    // 3.5"/HDV is mounted + booted through insertAndBootImage on activation.
    std::vector<fs::path> found;
    for (const auto& dir : dirs) {
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            if (host.classify(pom2::utf8(it->path())) == Media::Unsupported)
                continue;
            found.push_back(it->path());
        }
    }
    // Sort: siblings of the mounted disk first, then alphabetical by filename.
    std::sort(found.begin(), found.end(), [&](const fs::path& a, const fs::path& b) {
        const bool sa = isSibling(a), sb = isSibling(b);
        if (sa != sb) return sa;
        return pom2::utf8(a.filename()) < pom2::utf8(b.filename());
    });

    // Mark the disk currently in the boot drive so the list shows a ● next to
    // it and the cursor lands on it. Match canonically: the mounted path may
    // be relative (kiosk launched as `POM2 games/foo.dsk`) while scanned
    // entries come out of canonicalized dirs.
    std::error_code ecCur;
    const fs::path curCanon = cur.empty()
        ? fs::path{} : fs::weakly_canonical(pom2::fsPath(cur), ecCur);
    mountedPath_ = cur;
    for (const auto& p : found) {
        const std::string name = pom2::utf8(p.filename());
        const bool isMounted = !cur.empty() &&
            (pom2::utf8(p) == cur ||
             (!ecCur && !curCanon.empty() && p == curCanon));
        if (isMounted) {
            disk_ = int(disks_.size());
            // Adopt the scanned spelling so the render loop's exact string
            // compare against the listed path draws the ● marker.
            mountedPath_ = pom2::utf8(p);
        }
        disks_.push_back({pom2::utf8(p), name});
    }

    if (disks_.empty())
        status_ = "No disks found in the scanned folder(s)";
}

void Kiosk::mountSelected(Host& host)
{
    if (disk_ < 0 || disk_ >= int(disks_.size())) return;

    const std::string path  = disks_[disk_].path;
    const std::string label = disks_[disk_].label;

    // 3.5" and HDV volumes are boot media, not swap-in-place floppies: route
    // them into the right card and cold-boot straight away (like the CLI
    // launcher). 5.25" keeps the flip-disk gesture: hot-swap, no reboot.
    const auto kind = host.classify(path);
    if (kind == Media::Unsupported) {
        status_ = "Disk no longer available: " + label;
        return;
    }
    if (kind == Media::Boot) {
        syncPause(host, false);          // let the worker run for the boot
        std::string err;
        if (host.boot(path, err)) {
            mountedPath_ = path;
            open_ = false;     // booted → back to the game
        } else {
            status_ = "Boot failed: " + err;
        }
        return;
    }

    if (!host.mountedDisk()) { status_ = "No Disk II card in this config"; return; }

    std::string mountErr;
    const bool ok = host.swap(path, mountErr);
    if (ok) {
        // Keep the menu open so the user can chain a Restart (reboot on the
        // just-mounted disk) without reopening; B / Start dismisses it.
        mountedPath_ = path;
        bootSlot_ = 0;             // RESTART is for this disk now
        status_ = "Mounted " + label + " — pick RESTART to reboot on it";
    } else {
        status_ = "Mount failed: " + mountErr;
    }
}

void Kiosk::scanBrowse(const std::string& dir)
{
    namespace fs = std::filesystem;
    subdirs_.clear();
    std::error_code ec;
    for (fs::directory_iterator it(pom2::fsPath(dir), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (it->is_directory(e2)) subdirs_.push_back(pom2::utf8(it->path()));
    }
    std::sort(subdirs_.begin(), subdirs_.end(),
              [](const std::string& a, const std::string& b) {
                  return pom2::utf8(pom2::fsPath(a).filename()) < pom2::utf8(pom2::fsPath(b).filename());
              });
    browse_ = 0;
}

void Kiosk::computeShortcuts()
{
    namespace fs = std::filesystem;
    shortcuts_.clear();
    auto add = [&](const std::string& path, const std::string& label, Place place) {
        std::error_code ec;
        if (!fs::is_directory(pom2::fsPath(path), ec)) return;
        for (const auto& shortcut : shortcuts_)
            if (shortcut.path == path) return;
        shortcuts_.push_back({path, label, place});
    };
    add("/", "/ (filesystem root)", Place::Root);
    if (const std::string home = pom2::envUtf8("HOME"); !home.empty())
        add(home, "Home", Place::Home);
    // Removable-media mount points (guarded so each OS only shows what exists).
    const char* user = std::getenv("USER");
    std::vector<std::string> roots{ "/Volumes" };
    if (user) { roots.push_back(std::string("/run/media/") + user);
                roots.push_back(std::string("/media/") + user); }
    roots.push_back("/mnt");
    for (const auto& r : roots) {
        std::error_code ec;
        if (!fs::is_directory(pom2::fsPath(r), ec)) continue;
        for (fs::directory_iterator it(pom2::fsPath(r), ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (it->is_directory(e2))
                add(pom2::utf8(it->path()),
                    pom2::utf8(it->path().filename()), Place::Volume);
        }
    }
}

} // namespace pom2::kiosk
