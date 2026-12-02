// POM2 — GPL-3.0-or-later
// SessionMedia — see the header.
#include "SessionMedia.h"

#include "Block512Backing.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "EmulationController.h"
#include "Memory.h"
#include "MountableMediaCard.h"
#include "RewindBuffer.h"
#include "SessionLoadQueue.h"
#include "SlotBus.h"
#include "SnapshotIO.h"
#include "Utf8Path.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pom2 {
namespace {

constexpr uint8_t kRecordVersion = 1;
constexpr std::size_t kMaxRecordBytes =
    2 + kMaxSessionHostPaths * (4 + kMaxSessionHostPathBytes);

bool validDriveAddress(int slot, int drive)
{
    return slot == 0 ? (drive >= 0 && drive < EmulationController::kSony35Drives)
                     : (slot >= 1 && slot <= 7 && drive >= 0 && drive < 14);
}

// ── The swap with no UI owner ───────────────────────────────────────────
// Tests and a host without the window. Each kind in the two phases
// MediaMount.h asks for: the file read with no lock, the lock for the swap.

bool swapDiskII(EmulationController& ctrl, int slot, int drive,
                const std::string& path, std::string& error)
{
    bool writeBack = false;
    {
        auto state = ctrl.lockState();
        auto* card = dynamic_cast<DiskIICard*>(state.memory().slotBus().peripheral(slot));
        if (!card) { error = "no Disk II in slot " + std::to_string(slot); return false; }
        if (!DiskIICard::validDrive(drive)) { error = "a Disk II has drives 1 and 2"; return false; }
        writeBack = card->isWriteBackEnabled();
    }
    // Heap: a DiskImage is ~242 KB, and this can run on a 512 KB thread stack.
    auto prepared = std::make_unique<DiskImage>();
    if (!DiskIICard::prepareDisk(path, writeBack, *prepared, error)) return false;
    // A dirty host-backed outgoing disk is saved here, unlocked; a session's
    // detached copy has nothing to save (DiskImage::hasPendingWriteBack).
    { std::string ignored; (void)ctrl.syncFloppyMedia(ignored); }
    auto state = ctrl.lockState();
    auto* card = dynamic_cast<DiskIICard*>(state.memory().slotBus().peripheral(slot));
    if (!card) { error = "the Disk II in slot " + std::to_string(slot) + " went away"; return false; }
    // installDisk commits a write burst in flight to the OUTGOING image first
    // (commitInFlightWrite); a session's detached copy keeps it in memory and
    // is then dropped — saveDirty returns early on a session medium.
    if (!card->installDisk(drive, std::move(*prepared))) { error = card->getLastError(drive); return false; }
    ctrl.rewind().clear();      // every frame was captured against the old disk
    return true;
}

bool swapBay(EmulationController& ctrl, int slot, int bay,
             const std::string& path, std::string& error)
{
    // The kind check mountIntoDrive makes: a disk only goes into a drive made
    // for it (an HDV bay adopts any 512-byte-block image).
    const DiskSlotClass kind = classifyDiskForSlot(path);
    {
        auto state = ctrl.lockState();
        auto* media = dynamic_cast<MountableMediaCard*>(state.memory().slotBus().peripheral(slot));
        if (!media) { error = "no drive in slot " + std::to_string(slot); return false; }
        if (bay < 0 || bay >= media->bayCount()) {
            error = "the card in slot " + std::to_string(slot) + " has " +
                    std::to_string(media->bayCount()) + " drive(s)";
            return false;
        }
        const MediaBayInfo info = media->bayInfo(bay);
        const bool fits = info.typeKey == "35"  ? kind == DiskSlotClass::Sony35
                        : info.typeKey == "hdv" ? kind == DiskSlotClass::Hdv
                        : (kind == DiskSlotClass::Sony35 || kind == DiskSlotClass::Hdv);
        if (!fits) {
            error = sessionDriveName(slot, bay) + " does not take " +
                    std::filesystem::u8path(path).filename().u8string();
            return false;
        }
    }
    // The outgoing host-backed media saved unlocked (a session's detached
    // copy has nothing to save); then the incoming one read unlocked.
    { std::string ignored; (void)ctrl.syncBlockMedia(ignored); (void)ctrl.syncFloppyMedia(ignored); }
    Block512Backing::PreparedImage prepared;
    std::string prepareError;
    const bool preparedOk = Block512Backing::readImageFile(path, prepared, prepareError);
    auto state = ctrl.lockState();
    auto* media = dynamic_cast<MountableMediaCard*>(state.memory().slotBus().peripheral(slot));
    if (!media || bay >= media->bayCount()) { error = "the card in slot " + std::to_string(slot) + " went away"; return false; }
    std::string adoptError;
    // The 3.5" unit has no block backing: its adopt declines and its one-phase
    // mount is the only form it has — as StorageCoordinator::mountMediaBay.
    if (!(preparedOk && media->adoptBay(bay, std::move(prepared), adoptError)) &&
        !media->mountBay(bay, path, error)) {
        if (error.empty()) error = !adoptError.empty() ? adoptError : prepareError;
        return false;
    }
    ctrl.rewind().clear();
    return true;
}

bool swapOnboardSony(EmulationController& ctrl, int drive, const std::string& path,
                     std::string& error)
{
    {
        auto state = ctrl.lockState();
        if (!state.memory().isIIcPlus()) {
            error = "the on-board 3.5\" drives are a //c Plus's";
            return false;
        }
    }
    if (drive < 0 || drive >= EmulationController::kSony35Drives) { error = "no such 3.5\" drive"; return false; }
    if (classifyDiskForSlot(path) != DiskSlotClass::Sony35) {
        error = sessionDriveName(0, drive) + " does not take " +
                std::filesystem::u8path(path).filename().u8string();
        return false;
    }
    // EmulationController::mount35 is the two-phase mount the //c+ path uses:
    // it lets a pending firmware eject land, saves a dirty host-backed
    // outgoing disk unlocked (a session's copy has none), swaps, and pulses
    // the disk-change flip-flop (Sony35Drive::notifyMediaChange) — the
    // "disk switched" the firmware's SmartPort STATUS reports after a swap.
    if (!ctrl.mount35(drive, path, /*click=*/false)) {
        auto state = ctrl.lockState();
        (void)state;
        error = ctrl.disk35(drive).lastError();
        if (error.empty()) error = "3.5-inch mount failed";
        return false;
    }
    auto state = ctrl.lockState();
    (void)state;
    ctrl.rewind().clear();
    return true;
}

bool decodeUtf8(const std::string& s)
{
    std::size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) { ++i; continue; }
        std::size_t n = 0;
        uint32_t cp = 0, min = 0;
        if      ((c & 0xE0) == 0xC0) { n = 1; cp = c & 0x1F; min = 0x80; }
        else if ((c & 0xF0) == 0xE0) { n = 2; cp = c & 0x0F; min = 0x800; }
        else if ((c & 0xF8) == 0xF0) { n = 3; cp = c & 0x07; min = 0x10000; }
        else return false;
        if (s.size() - i <= n) return false;     // fewer than n continuation bytes
        for (std::size_t k = 1; k <= n; ++k) {
            const unsigned char d = static_cast<unsigned char>(s[i + k]);
            if ((d & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (d & 0x3F);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += n + 1;
    }
    return true;
}

}  // namespace

std::string sessionDriveName(int slot, int drive)
{
    if (slot == 0)
        return drive == 0 ? std::string("the internal 3.5\" drive")
                          : "external 3.5\" drive " + std::to_string(drive);
    return "s" + std::to_string(slot) + "d" + std::to_string(drive + 1);
}

bool validSessionHostPathText(const std::string& text)
{
    if (text.empty() || text.size() > kMaxSessionHostPathBytes) return false;
    for (unsigned char c : text)
        if (c < 0x20 || c == 0x7F) return false;
    return decodeUtf8(text);
}

void collectSessionHostPaths(EmulationController& ctrl, Memory& memory,
                             std::vector<SessionHostPath>& out)
{
    out.clear();
    // Only a path; whether it is a file is decided unlocked, at the save.
    // A floppy's is `persistedPath()`, a bay's `remountPath()`: a diverted
    // mount reopens its sibling, never the image another program rewrote
    // meanwhile.
    auto add = [&out](int slot, int drive, const std::string& path) {
        if (!path.empty()) out.push_back({slot, drive, path});
    };
    for (int slot = 1; slot <= 7; ++slot) {
        SlotPeripheral* card = memory.slotBus().peripheral(slot);
        if (auto* disk = dynamic_cast<DiskIICard*>(card)) {
            for (int d = 0; d < DiskIICard::kDriveCount; ++d) {
                const DiskImage& image = disk->driveImage(d);
                if (image.isLoaded() && !image.isSessionMedia()) add(slot, d, image.persistedPath());
            }
        } else if (auto* media = dynamic_cast<MountableMediaCard*>(card)) {
            for (int b = 0; b < media->bayCount() && b < 14; ++b) {
                const MediaBayInfo info = media->bayInfo(b);
                // A host folder's "path" is a label; a session copy has none.
                if (info.loaded && info.hostFolder.empty() && info.persistenceState != "session")
                    add(slot, b, info.remountPath());
            }
        }
    }
    if (memory.isIIcClass())
        for (int i = 0; i < EmulationController::kSony35Drives; ++i) {
            const Disk35Image& image = ctrl.disk35(i);
            if (image.isLoaded() && !image.isSessionMedia()) add(0, i, image.persistedPath());
        }
}

void appendSessionHostPaths(std::vector<uint8_t>& core,
                            std::vector<SessionHostPath> paths,
                            std::vector<std::string>* dropped)
{
    std::vector<SessionHostPath> kept;
    for (auto& entry : paths) {
        const std::string name = sessionDriveName(entry.slot, entry.drive);
        if (!validDriveAddress(entry.slot, entry.drive)) continue;
        // Text first: a byte string that is not UTF-8 never reaches u8path,
        // which may throw on one (Windows).
        if (!validSessionHostPathText(entry.path)) {
            if (dropped) dropped->push_back(name + ": its path is not plain UTF-8 text");
            continue;
        }
        std::error_code ec;
        const auto absolute = std::filesystem::absolute(std::filesystem::u8path(entry.path), ec);
        if (ec || !std::filesystem::is_regular_file(absolute, ec) || ec) {
            // A session's own copy, a host-folder label, a medium whose file
            // is gone: nothing to reopen.
            continue;
        }
        entry.path = absolute.lexically_normal().u8string();
        if (!validSessionHostPathText(entry.path)) {
            if (dropped) dropped->push_back(name + ": its absolute path is too long");
            continue;
        }
        const bool duplicate = std::any_of(kept.begin(), kept.end(), [&](const SessionHostPath& k) {
            return k.slot == entry.slot && k.drive == entry.drive;
        });
        if (!duplicate && kept.size() < kMaxSessionHostPaths) kept.push_back(std::move(entry));
    }
    if (kept.empty()) return;
    std::vector<uint8_t> payload{kRecordVersion, static_cast<uint8_t>(kept.size())};
    for (const auto& entry : kept) {
        payload.push_back(static_cast<uint8_t>(entry.slot));
        payload.push_back(static_cast<uint8_t>(entry.drive));
        payload.push_back(static_cast<uint8_t>(entry.path.size()));
        payload.push_back(static_cast<uint8_t>(entry.path.size() >> 8));
        payload.insert(payload.end(), entry.path.begin(), entry.path.end());
    }
    appendSessionCoreSection(core, kSessionHostPathSection, payload);
}

void appendSessionCoreSection(std::vector<uint8_t>& core, const char* name,
                              const std::vector<uint8_t>& payload)
{
    // The section framed by SnapshotWriter itself, minus its file header, so
    // the bytes are exactly what every snapshot reader walks.
    std::vector<uint8_t> header, framed;
    { SnapshotWriter w(header, 0); (void)w.finish(); }
    {
        SnapshotWriter w(framed, 0);
        w.writeSection(name, payload.data(), payload.size());
        (void)w.finish();
    }
    if (framed.size() > header.size())
        core.insert(core.end(), framed.begin() + static_cast<std::ptrdiff_t>(header.size()), framed.end());
}

bool findSessionCoreSection(const std::vector<uint8_t>& core, const char* name,
                            std::size_t maxBytes, std::vector<uint8_t>& payload,
                            bool& found, std::string& error)
{
    found = false;
    payload.clear();
    if (core.empty()) return true;
    SnapshotReader r(core.data(), core.size());
    if (!r.good()) return true;              // the core's own restore reports it
    std::string section;
    std::uint32_t length = 0;
    while (r.nextSection(section, length)) {
        if (section != name) { r.skipCurrentSection(); continue; }
        if (found || length > maxBytes) {
            error = std::string("invalid session ") + name + " section"; return false;
        }
        found = true;
        payload.resize(length);
        if (length) r.readBytes(payload.data(), payload.size());
        if (!r.good()) { error = std::string("invalid session ") + name + " section"; return false; }
    }
    return true;
}

namespace {
// "/net" or "/net/…" after a LEXICAL normalisation ("/./net/h", "/x/../net/h",
// "//net" are the same directory to the kernel) — still no file call.
bool namesAutomountNet(const std::string& p)
{
    std::vector<std::string> parts;
    std::size_t i = 0;
    while (i < p.size()) {
        while (i < p.size() && p[i] == '/') ++i;
        const std::size_t start = i;
        while (i < p.size() && p[i] != '/') ++i;
        const std::string part = p.substr(start, i - start);
        if (part.empty() || part == ".") continue;
        if (part == "..") { if (!parts.empty()) parts.pop_back(); continue; }
        parts.push_back(part);
        if (parts.size() != 1) continue;
#ifdef __APPLE__
        // A macOS volume is case-insensitive by default: "/NET/host" and
        // "/Net/host" reach the same automount as "/net/host".
        std::string folded = part;
        for (char& c : folded) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if (folded == "net") return true;
#else
        if (part == "net") return true;
#endif
    }
    return false;
}
}  // namespace

HostPathShape hostPathShape(const std::string& p, bool hostIsWindows)
{
    if (p.empty()) return HostPathShape::Relative;
    const auto slash = [](char c) { return c == '/' || c == '\\'; };
    const bool drive = p.size() >= 3 &&
        ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
        p[1] == ':' && slash(p[2]);
    // Two leading separators, either spelling: a UNC share, or the Win32
    // "\\?\" / "\\.\" prefixes (which reach a share as "\\?\UNC\…"). On a
    // POSIX host "//x" is the same directory as "/x" to the kernel, but no
    // path a POM2 save records starts that way, so it is refused there too.
    const bool unc = p.size() >= 2 && slash(p[0]) && slash(p[1]);
    if (unc) return HostPathShape::Network;
    if (!hostIsWindows && p[0] == '/' && namesAutomountNet(p)) return HostPathShape::Network;
    if (hostIsWindows) {
        if (drive) return HostPathShape::Native;
        // Rooted with no drive ("/home/x", "\\x"): nothing a save on Windows
        // writes (it records C:\…), so another system's.
        if (slash(p[0])) return HostPathShape::Foreign;
        return HostPathShape::Relative;   // "x.dsk", "C:x.dsk" (drive-relative)
    }
    if (p[0] == '/') return HostPathShape::Native;
    if (drive) return HostPathShape::Foreign;
    return HostPathShape::Relative;
}

HostPathShape hostPathShapeHere(const std::string& p)
{
#ifdef _WIN32
    return hostPathShape(p, true);
#else
    return hostPathShape(p, false);
#endif
}

bool physicallyReachesAutomount(const std::string& p, const std::filesystem::path& inside)
{
#ifdef _WIN32
    (void)p; (void)inside;
    return false;
#else
    if (p.empty() || p[0] != '/') return false;
    const auto split = [](const std::string& s) {
        std::vector<std::string> parts;
        std::size_t i = 0;
        while (i < s.size()) {
            while (i < s.size() && s[i] == '/') ++i;
            const std::size_t start = i;
            while (i < s.size() && s[i] != '/') ++i;
            if (i > start) parts.push_back(s.substr(start, i - start));
        }
        return parts;
    };
    const auto join = [](const std::vector<std::string>& parts) {
        std::string s;
        for (const auto& part : parts) s += "/" + part;
        return s.empty() ? std::string("/") : s;
    };
    // A working directory already on a host under /net is mounted: walking
    // its ancestors or below it dials no one new. /net itself names no host.
    std::vector<std::string> allowed;
    if (!inside.empty()) {
        const std::string root = pom2::utf8(inside.lexically_normal());
        if (!root.empty() && root[0] == '/' && namesAutomountNet(root)) allowed = split(root);
        if (allowed.size() < 2) allowed.clear();
    }
    const auto permitted = [&](const std::vector<std::string>& at) {
        if (allowed.empty()) return false;
        const std::size_t n = std::min(at.size(), allowed.size());
        return std::equal(at.begin(), at.begin() + static_cast<std::ptrdiff_t>(n), allowed.begin());
    };
    std::vector<std::string> resolved;          // physical: no symlink in it
    const std::vector<std::string> given = split(p);
    std::vector<std::string> rest(given.rbegin(), given.rend());   // next at the back
    bool walking = true;                        // false past a missing component
    int links = 0;
    while (!rest.empty()) {
        std::string part = std::move(rest.back());
        rest.pop_back();
        if (part == ".") continue;
        if (part == "..") { if (!resolved.empty()) resolved.pop_back(); continue; }
        resolved.push_back(std::move(part));
        const std::string here = join(resolved);
        // Before the lookup: lstat("/net/host") is what makes autofs dial.
        if (namesAutomountNet(here) && !permitted(resolved)) return true;
        if (!walking) continue;
        struct stat st{};
        if (::lstat(here.c_str(), &st) != 0) { walking = false; continue; }
        if (!S_ISLNK(st.st_mode)) continue;
        // The kernel gives up first (ELOOP: 40 on Linux, 32 on macOS), so
        // nothing past this many links is ever opened.
        if (++links > 40) return false;
        std::vector<char> buffer(static_cast<std::size_t>(st.st_size > 0 ? st.st_size : 0) + 4096);
        const ssize_t n = ::readlink(here.c_str(), buffer.data(), buffer.size());
        if (n <= 0 || static_cast<std::size_t>(n) >= buffer.size()) { walking = false; continue; }
        const std::string target(buffer.data(), static_cast<std::size_t>(n));
        resolved.pop_back();
        if (target[0] == '/') resolved.clear();
        const std::vector<std::string> spliced = split(target);
        rest.insert(rest.end(), spliced.rbegin(), spliced.rend());
    }
    return false;
#endif
}

std::string approvedHostPathSpelling(const std::string& given,
                                     const std::filesystem::path& canonical)
{
    namespace fs = std::filesystem;
    const std::string approved = pom2::utf8(canonical);
    if (hostPathShapeHere(approved) != HostPathShape::Network) return approved;
    std::error_code ec;
    const fs::path spelled = fs::absolute(pom2::fsPath(given), ec).lexically_normal();
    if (ec || hostPathShapeHere(pom2::utf8(spelled)) == HostPathShape::Network) return approved;
    // Resolved again now: a ".." through a link, or a junction, that the
    // lexical fold read differently leaves the canonical form in place.
    const fs::path again = fs::weakly_canonical(spelled, ec);
    return !ec && again == canonical ? pom2::utf8(spelled) : approved;
}

std::string unfollowedHostPathReason(const std::string& p)
{
    switch (hostPathShapeHere(p)) {
    case HostPathShape::Native:
        // The text is local; its symlinks may not be ("/var/run/../net/h").
        if (physicallyReachesAutomount(p)) return "is a network path; it was not opened";
        return {};
    case HostPathShape::Network:  return "is a network path; it was not opened";
    case HostPathShape::Foreign:
    case HostPathShape::Relative: break;
    }
    return "is not a path on this computer";
}

bool reachesNetworkFrom(const std::string& p, const std::filesystem::path& base)
{
    namespace fs = std::filesystem;
    // Purely lexical: "/" joins and lexically_normal folds "." and "..";
    // neither stats anything, so "../../net/host/x" is caught before the
    // first call that would make the automounter (or SMB) dial out.
    const fs::path given = pom2::fsPath(p);
    const fs::path full = (given.is_absolute() ? given : base / given).lexically_normal();
    if (hostPathShapeHere(pom2::utf8(full)) != HostPathShape::Network) return false;
    // A working directory that already sits on a share is the user's own
    // choice: a path that stays inside it is not a new destination.
    fs::path root = base.lexically_normal();
    if (root.filename().empty() && root.has_relative_path()) root = root.parent_path();
    if (hostPathShapeHere(pom2::utf8(root)) != HostPathShape::Network) return true;
    auto r = root.begin(), q = full.begin();
    for (; r != root.end(); ++r, ++q)
        if (q == full.end() || *r != *q) return true;
    return false;
}

bool readSessionHostPaths(const std::vector<uint8_t>& core,
                          std::vector<SessionHostPath>& out, std::string& error)
{
    out.clear();
    std::vector<uint8_t> bytes;
    bool found = false;
    if (!findSessionCoreSection(core, kSessionHostPathSection, kMaxRecordBytes, bytes, found, error)) {
        error = "invalid session host-path record"; return false;
    }
    if (!found) return true;
    std::vector<SessionHostPath> staged;
    if (bytes.size() < 2 || bytes[0] != kRecordVersion || bytes[1] == 0 ||
        bytes[1] > kMaxSessionHostPaths) {
        error = "invalid session host-path record"; return false;
    }
    std::size_t pos = 2;
    for (unsigned i = 0; i < bytes[1]; ++i) {
        if (bytes.size() - pos < 4) { error = "invalid session host-path record"; return false; }
        SessionHostPath entry;
        entry.slot  = bytes[pos];
        entry.drive = bytes[pos + 1];
        const std::size_t n = std::size_t(bytes[pos + 2]) | (std::size_t(bytes[pos + 3]) << 8);
        pos += 4;
        if (!validDriveAddress(entry.slot, entry.drive) || n > bytes.size() - pos) {
            error = "invalid session host-path record"; return false;
        }
        entry.path.assign(reinterpret_cast<const char*>(bytes.data() + pos), n);
        pos += n;
        const bool duplicate = std::any_of(staged.begin(), staged.end(), [&](const SessionHostPath& k) {
            return k.slot == entry.slot && k.drive == entry.drive;
        });
        if (duplicate || !validSessionHostPathText(entry.path)) {
            error = "invalid session host-path record"; return false;
        }
        staged.push_back(std::move(entry));
    }
    if (pos != bytes.size()) { error = "invalid session host-path record"; return false; }
    out = std::move(staged);
    return true;
}

bool mountSessionDrive(EmulationController& ctrl, int slot, int drive,
                       const std::string& path, std::string& error)
{
    if (!validDriveAddress(slot, drive)) { error = "no such drive"; return false; }
    // A block transfer the guest had begun on that drive, asked before the
    // swap (the caller holds the machine still, so nothing moves meanwhile).
    int inFlight = 0;
    if (slot >= 1) {
        auto state = ctrl.lockState();
        if (auto* media = dynamic_cast<MountableMediaCard*>(state.memory().slotBus().peripheral(slot)))
            inFlight = media->transferInFlight(drive);
    }
    bool ok = false;
    if (auto queue = ctrl.sessionLoadQueue()) ok = queue->mount(slot, drive, path, error);
    else if (slot == 0) ok = swapOnboardSony(ctrl, drive, path, error);
    else {
        bool diskII = false;
        { auto state = ctrl.lockState();
          diskII = dynamic_cast<DiskIICard*>(state.memory().slotBus().peripheral(slot)) != nullptr; }
        ok = diskII ? swapDiskII(ctrl, slot, drive, path, error)
                    : swapBay(ctrl, slot, drive, path, error);
    }
    if (ok && inFlight > 0) {
        auto state = ctrl.lockState();
        if (auto* media = dynamic_cast<MountableMediaCard*>(state.memory().slotBus().peripheral(slot)))
            media->failInterruptedTransfer(drive, inFlight);
    }
    return ok;
}

int reopenSessionDisks(EmulationController& ctrl,
                       const std::vector<SessionHostPath>& recorded,
                       const std::vector<std::pair<int, int>>& explicitDrives,
                       std::vector<std::string>& kept, bool screened)
{
    int reopened = 0;
    for (const auto& entry : recorded) {
        if (std::find(explicitDrives.begin(), explicitDrives.end(),
                      std::make_pair(entry.slot, entry.drive)) != explicitDrives.end())
            continue;                        // an explicit mount wins
        const std::string name = sessionDriveName(entry.slot, entry.drive);
        const std::string keeps = name + " kept the session's copy: ";
        // From the text alone, before any file call: a path on another
        // machine (a share, an automount) is never touched — probing it is
        // already a network connection, credentials included on Windows —
        // and a path saved on another system (C:\… on a Mac, /home/… on
        // Windows) is not tried. Skipped when the caller screened the
        // RECORDED text itself and handed over its fence's canonical form:
        // that form may legitimately read as a share (a working directory
        // or a user profile on one) and must not be refused for it.
        if (!screened) {
            const std::string why = unfollowedHostPathReason(entry.path);
            if (!why.empty()) {
                kept.push_back(keeps + entry.path + " " + why);
                continue;
            }
        }
        std::error_code ec;
        const auto file = std::filesystem::u8path(entry.path);
        if (!std::filesystem::is_regular_file(file, ec)) {
            kept.push_back(keeps + entry.path + " is missing");
            continue;
        }
        std::string error;
        if (!mountSessionDrive(ctrl, entry.slot, entry.drive, entry.path, error)) {
            kept.push_back(keeps + error);
            continue;
        }
        ++reopened;
    }
    return reopened;
}

}
