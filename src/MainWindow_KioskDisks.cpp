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

#include "MainWindow.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "EmulationController.h"
#include "IconsFontAwesome6.h"
#include "Logger.h"
#include "MediaMount.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

// Extra ROM folders persist OUTSIDE state.cfg (kiosk keeps its main config
// read-only), in a sibling "kiosk_romdirs.txt" — one absolute path per line.
static std::filesystem::path kioskRomDirsFile(const pom2::Settings& s)
{
    return pom2::settingsSidePath(s.getStorePath(), "kiosk_romdirs.txt");
}

DiskIICard* MainWindow::kioskBootDiskCard()
{
    // Prefer the conventional boot slot 6; fall back to the primary card.
    for (auto* c : diskIICards()) if (c && c->getSlot() == 6) return c;
    return primaryDiskII();
}

// Rebuild the GAMES list from the booted disk's folder + the extra ROM
// folders. Split from openKioskStartMenu so the RomDirs page can refresh the
// list on its way back — otherwise a folder added/removed there is invisible
// until the menu is closed and reopened.
void MainWindow::kioskRescanDisks()
{
    kioskDiskPaths_.clear();
    kioskDiskLabels_.clear();
    kioskDiskSel_ = 0;
    kioskStatus_.clear();

    namespace fs = std::filesystem;
    std::error_code ec;

    DiskIICard* boot = kioskBootDiskCard();
    // Copied UNDER the lock. getDiskPath() hands back a reference into live
    // DiskImage state, and the AI control server's HTTP thread reassigns that
    // very string on /disk and /eject — copy-constructing from it while its
    // heap buffer is being freed is a garbage path at best and a segfault at
    // worst. renderStatusBar already snapshots for exactly this reason.
    std::string cur;
    if (boot) {
        std::lock_guard<std::mutex> lk(controller->stateMutex());
        cur = boot->getDiskPath(0);
    }

    // Scan the booted disk's own folder PLUS every configured extra ROM
    // folder. Unlike the old build we do NOT filter out unrelated titles:
    // we keep every mountable 5.25" image and SORT by name-proximity so the
    // current title's other sides float to the top while
    // the rest of the collection stays reachable below.
    std::vector<fs::path> dirs;
    auto addDir = [&](const fs::path& d) {
        if (d.empty() || !fs::is_directory(d, ec)) return;
        const fs::path norm = fs::weakly_canonical(d, ec);
        const fs::path key   = ec ? d : norm;
        for (const auto& e : dirs) if (e == key) return;   // dedup
        dirs.push_back(key);
    };
    // Absolute: `--kiosk foo.dsk` from the disk's own folder names none.
    for (const std::string& played : {cur, kioskBootPath_})
        if (!played.empty()) addDir(fs::absolute(pom2::fsPath(played), ec).parent_path());
    for (const auto& d : kioskRomDirs_) addDir(pom2::fsPath(d));

    if (dirs.empty()) {
        kioskStatus_ = boot ? "No disk folder to browse — add one via ROM folders"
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
    const std::string curName = cur.empty() ? std::string{}
                                            : pom2::utf8(pom2::fsPath(cur).filename());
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
            if (classifyDiskForSlot(pom2::utf8(it->path())) == DiskSlotClass::Unknown)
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
    kioskMountedPath_ = cur;
    for (const auto& p : found) {
        const std::string name = pom2::utf8(p.filename());
        const bool isMounted = !cur.empty() &&
            (pom2::utf8(p) == cur ||
             (!ecCur && !curCanon.empty() && p == curCanon));
        if (isMounted) {
            kioskDiskSel_     = int(kioskDiskPaths_.size());
            // Adopt the scanned spelling so the render loop's exact string
            // compare against kioskDiskPaths_ draws the ● marker.
            kioskMountedPath_ = pom2::utf8(p);
        }
        kioskDiskPaths_.push_back(pom2::utf8(p));
        kioskDiskLabels_.push_back(name);
    }

    if (kioskDiskPaths_.empty())
        kioskStatus_ = "No disks found in the scanned folder(s)";

    pom2::log().info("Kiosk", "disk scan: " +
                     std::to_string(kioskDiskPaths_.size()) + " disk(s) across " +
                     std::to_string(dirs.size()) + " folder(s)");
}

void MainWindow::kioskMountSelected()
{
    if (kioskDiskSel_ < 0 || kioskDiskSel_ >= int(kioskDiskPaths_.size())) return;

    const std::string path  = kioskDiskPaths_[kioskDiskSel_];
    const std::string label = kioskDiskLabels_[kioskDiskSel_];

    // 3.5" and HDV volumes are boot media, not swap-in-place floppies: route
    // them into the right card and cold-boot straight away (like the CLI
    // launcher). 5.25" keeps the flip-disk gesture: hot-swap, no reboot.
    if (classifyDiskForSlot(path) != DiskSlotClass::Floppy525) {
        kioskSetPaused(false);          // let the worker run for the boot
        std::string err;
        if (insertAndBootImage(path, err)) {
            kioskMountedPath_ = path;
            kioskMenuOpen_ = false;     // booted → back to the game
        } else {
            kioskStatus_ = "Boot failed: " + err;
        }
        return;
    }

    DiskIICard* boot = kioskBootDiskCard();
    if (!boot) { kioskStatus_ = "No Disk II card in this config"; return; }

    // Two-phase: the file read happens here, unlocked; MediaMount takes the
    // lock only to swap the finished image in. In kiosk the window has no
    // other affordance, so a stall would look exactly like a hang.
    std::string mountErr;
    const bool ok = pom2::mountDiskII(*controller, *boot, 0, path, mountErr);
    if (ok) {
        // Keep the menu open so the user can chain a Restart (reboot on the
        // just-mounted disk) without reopening; B / Start dismisses it.
        kioskMountedPath_ = path;
        kioskBootSlot_ = 0;             // RESTART is for this disk now
        kioskStatus_ = "Mounted " + label + " — pick RESTART to reboot on it";
    } else {
        kioskStatus_ = "Mount failed: " + mountErr;
    }
}

void MainWindow::kioskScanBrowse(const std::string& dir)
{
    namespace fs = std::filesystem;
    kioskBrowseSubdirs_.clear();
    std::error_code ec;
    for (fs::directory_iterator it(pom2::fsPath(dir), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (it->is_directory(e2)) kioskBrowseSubdirs_.push_back(pom2::utf8(it->path()));
    }
    std::sort(kioskBrowseSubdirs_.begin(), kioskBrowseSubdirs_.end(),
              [](const std::string& a, const std::string& b) {
                  return pom2::utf8(pom2::fsPath(a).filename()) < pom2::utf8(pom2::fsPath(b).filename());
              });
    kioskBrowseSel_ = 0;
}

void MainWindow::kioskComputeShortcuts()
{
    namespace fs = std::filesystem;
    kioskBrowseShortcutPaths_.clear();
    kioskBrowseShortcutLabels_.clear();
    auto add = [&](const std::string& path, const std::string& label) {
        std::error_code ec;
        if (!fs::is_directory(pom2::fsPath(path), ec)) return;
        if (std::find(kioskBrowseShortcutPaths_.begin(), kioskBrowseShortcutPaths_.end(),
                      path) != kioskBrowseShortcutPaths_.end()) return;   // dedup
        kioskBrowseShortcutPaths_.push_back(path);
        kioskBrowseShortcutLabels_.push_back(label);
    };
    add("/", std::string(ICON_FA_SERVER) + " / (filesystem root)");
    if (const std::string home = pom2::envUtf8("HOME"); !home.empty())
        add(home, std::string(ICON_FA_FOLDER_OPEN) + " Home");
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
                    std::string(ICON_FA_HARD_DRIVE) + " " + pom2::utf8(it->path().filename()));
        }
    }
}

void MainWindow::kioskLoadRomDirs()
{
    namespace fs = std::filesystem;
    kioskRomDirs_.clear();
    if (!settings) return;
    // Every listed folder, mounted or not: dropping the missing ones here and
    // saving was how a cabinet started once without its USB stick forgot the
    // stick's folder for good. The scan (addDir) skips what is not there.
    std::error_code ec;
    fs::path file = kioskRomDirsFile(*settings);
    const fs::path legacy = pom2::fsPath(settings->getStorePath()).parent_path() / "kiosk_romdirs.txt";
    if (!fs::exists(file, ec) && legacy != file) file = legacy;   // pre-dotfile name
    kioskRomDirs_ = pom2::readPathListFile(file);
}

void MainWindow::kioskSaveRomDirs()
{
    if (!settings) return;
    std::error_code ec;
    if (!pom2::writePathListFile(kioskRomDirsFile(*settings), kioskRomDirs_, ec))
        pom2::log().warn("Kiosk", "ROM folders not saved: " + ec.message());
}
