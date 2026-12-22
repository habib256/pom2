// POM2 — GPL-3.0-or-later
// SessionMedia — see the header.
#include "SessionMedia.h"

#include "Block512Backing.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "DiskImage.h"
#include "EmulationController.h"
#include "Logger.h"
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

#ifdef _WIN32
#include <cstdint>
#include <cstring>
#include <exception>
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <winioctl.h>     // FSCTL_GET_REPARSE_POINT
#  ifndef WC_ERR_INVALID_CHARS
#    define WC_ERR_INVALID_CHARS 0x00000080   // [B] WideCharToMultiByte (Vista+)
#  endif
#else
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#  ifdef __APPLE__
#    include <sys/param.h>
#    include <sys/mount.h>   // fstatfs: f_fstypename, f_mntfromname
#  endif
// The Linux walk reads the mount table (a browser build has no automounter,
// and Emscripten's headers are not Linux's).
#  if defined(__linux__) && !defined(__EMSCRIPTEN__)
#    define POM2_WALK_LINUX 1
#    include <cerrno>
#    include <sys/sysmacros.h>  // major, minor (glibc >= 2.28 no longer via sys/types.h)
#    include <sys/types.h>
#    include <sys/vfs.h>        // fstatfs, only when /proc is not mounted
#  endif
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
    // A drive the restored program is still writing to takes the disk too:
    // the write ends with the change, on the session's copy, and the
    // incoming file never takes the rest of that sector
    // (DiskIICard::endWriteForMediaChange). A burst on the OTHER drive is
    // committed to that drive's own image; the detached copy replaced here
    // is dropped unwritten — saveDirty returns early on a session medium.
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
                    pom2::utf8(pom2::fsPath(path).filename());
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
    // An adopt that declines or refuses falls back to the one-phase mount,
    // as StorageCoordinator::mountMediaBay does (MediaFileLock.h lists when).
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
                pom2::utf8(pom2::fsPath(path).filename());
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

bool wellFormedUtf8(const std::string& text)
{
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
        const auto absolute = std::filesystem::absolute(pom2::fsPath(entry.path), ec);
        if (ec || !std::filesystem::is_regular_file(absolute, ec) || ec) {
            // A session's own copy, a host-folder label, a medium whose file
            // is gone: nothing to reopen.
            continue;
        }
        entry.path = pom2::utf8(absolute.lexically_normal());
        if (!validSessionHostPathText(entry.path)) {
            if (dropped) dropped->push_back(name + ": its absolute path is too long, or not plain UTF-8 text");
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
// How many leading components of `parts` spell the automounter's /net
// directory: 1 for "net", 4 for "System/Volumes/Data/net" on a Mac, 0 when
// they spell neither.
//
// [B] synthetic.conf(5), macOS 10.15+: the root mount point is read-only and
// "all writeable paths must reside on the data volume, which is mounted at
// /System/Volumes/Data". The automounter therefore mounts what auto_master
// names at the root on the data volume and links the root name to it:
// [A] measured on macOS 15.8, "map auto_home on /System/Volumes/Data/home"
// with /home a link to /System/Volumes/Data/home. A working directory and a
// canonical path hold no link, so they come back in that physical spelling.
// [F] That an enabled "/net -hosts" lands at /System/Volumes/Data/net the same
// way is inferred from auto_home, not observed (a default auto_master has /net
// commented out). Settled by: uncomment /net in /etc/auto_master, run
// `sudo automount -vc`, then `mount | grep -- -hosts`. The spelling is treated
// as the automounter's either way: nothing else lives there, so refusing it
// costs no one a disk.
std::size_t automountNetDepth(const std::vector<std::string>& parts)
{
#ifdef __APPLE__
    // A macOS volume is case-insensitive by default: "/NET/host" and
    // "/Net/host" reach the same automount as "/net/host".
    const auto is = [](const std::string& part, const char* lower) {
        std::string folded = part;
        for (char& c : folded) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        return folded == lower;
    };
    if (!parts.empty() && is(parts[0], "net")) return 1;
    if (parts.size() >= 4 && is(parts[0], "system") && is(parts[1], "volumes") &&
        is(parts[2], "data") && is(parts[3], "net")) return 4;
    return 0;
#else
    return !parts.empty() && parts[0] == "net" ? 1 : 0;
#endif
}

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
        // As soon as the prefix forms: a later ".." does not undo the lookup.
        if (automountNetDepth(parts) == parts.size()) return true;
    }
    return false;
}

#ifndef _WIN32
// The components of a POSIX path ("/a//b/" -> a, b), nothing folded.
std::vector<std::string> pathComponents(const std::string& s)
{
    std::vector<std::string> parts;
    std::size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == '/') ++i;
        const std::size_t start = i;
        while (i < s.size() && s[i] != '/') ++i;
        if (i > start) parts.push_back(s.substr(start, i - start));
    }
    return parts;
}

// `parts` with the automounter's /net spelt one way ("net"): a path under
// "/net/host" and one under "/System/Volumes/Data/net/host" are one place.
std::vector<std::string> oneNetSpelling(std::vector<std::string> parts)
{
    const std::size_t depth = automountNetDepth(parts);
    if (depth > 1) parts.erase(parts.begin(), parts.begin() + static_cast<std::ptrdiff_t>(depth - 1));
    if (depth) parts[0] = "net";
    return parts;
}
#endif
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

#ifdef _WIN32
namespace {
enum class WinLink { None, Link, Unreadable };

// The target a symbolic link or a junction at `at` names, read without
// following it. [B] Microsoft Learn: GetFileAttributesW and FindFirstFileExW
// report a link's own attributes (FindFirstFileExW its reparse tag, in
// dwReserved0); CreateFileW with FILE_FLAG_OPEN_REPARSE_POINT opens the
// reparse point itself; FSCTL_GET_REPARSE_POINT reads its data. None of them
// reaches what the link names. The SUBSTITUTE name is read, the one the I/O
// manager follows: the print name is display text a hand-made link may set
// to anything. [B] MS-FSCC § 2.1.2.4 (symbolic link) and § 2.1.2.5 (mount
// point): an 8-byte header, then four 16-bit fields (substitute offset and
// length, print offset and length, in bytes from the path buffer), then on a
// symbolic link only a 32-bit Flags (SYMLINK_FLAG_RELATIVE = 1), then the
// path buffer.
WinLink readWinLink(const std::wstring& at, std::wstring& target, bool& relative)
{
    WIN32_FIND_DATAW found{};
    const HANDLE find = ::FindFirstFileExW(at.c_str(), FindExInfoStandard, &found,
                                           FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) return WinLink::Unreadable;
    ::FindClose(find);
    // Only these two redirect a walk; a cloud placeholder (OneDrive) or a
    // deduplicated file is a reparse point that names no other place.
    const DWORD tag = found.dwReserved0;
    if (!(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        (tag != IO_REPARSE_TAG_SYMLINK && tag != IO_REPARSE_TAG_MOUNT_POINT))
        return WinLink::None;
    const HANDLE h = ::CreateFileW(at.c_str(), FILE_READ_ATTRIBUTES,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
                                   nullptr);
    if (h == INVALID_HANDLE_VALUE) return WinLink::Unreadable;
    std::vector<unsigned char> data(MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
    DWORD got = 0;
    const BOOL ok = ::DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, nullptr, 0, data.data(),
                                      static_cast<DWORD>(data.size()), &got, nullptr);
    ::CloseHandle(h);
    const auto u16 = [&](std::size_t pos) { return std::size_t(data[pos]) | (std::size_t(data[pos + 1]) << 8); };
    if (!ok || got < 16) return WinLink::Unreadable;
    const std::uint32_t now = std::uint32_t(u16(0) | (u16(2) << 16));
    if (now != IO_REPARSE_TAG_SYMLINK && now != IO_REPARSE_TAG_MOUNT_POINT) return WinLink::Unreadable;
    const std::size_t buffer = now == IO_REPARSE_TAG_SYMLINK ? 20 : 16;
    const std::size_t offset = u16(8), length = u16(10);
    if (got < buffer || length == 0 || (offset | length) % 2 || offset + length > got - buffer)
        return WinLink::Unreadable;
    target.assign(length / 2, L'\0');
    std::memcpy(&target[0], data.data() + buffer + offset, length);
    relative = buffer == 20 && (data[16] & 1) != 0;
    return WinLink::Link;
}

// True when `a` and `b` name the same directory entry — the link itself,
// opened without following it — by volume and file ID. [B] Microsoft
// Learn, FILE_ID_INFO: "the 128-bit file identifier … together with the
// volume serial number uniquely identifies a file on a single computer";
// the 64-bit index of BY_HANDLE_FILE_INFORMATION where a file system has no
// FileIdInfo (FAT). False when either cannot be opened.
bool sameWinEntry(const std::wstring& a, const std::wstring& b)
{
    const auto open = [](const std::wstring& at) {
        return ::CreateFileW(at.c_str(), FILE_READ_ATTRIBUTES,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    };
    const HANDLE ha = open(a);
    if (ha == INVALID_HANDLE_VALUE) return false;
    const HANDLE hb = open(b);
    if (hb == INVALID_HANDLE_VALUE) { ::CloseHandle(ha); return false; }
    bool same = false;
    FILE_ID_INFO ia{}, ib{};
    if (::GetFileInformationByHandleEx(ha, FileIdInfo, &ia, sizeof ia) &&
        ::GetFileInformationByHandleEx(hb, FileIdInfo, &ib, sizeof ib)) {
        same = ia.VolumeSerialNumber == ib.VolumeSerialNumber &&
               std::memcmp(&ia.FileId, &ib.FileId, sizeof ia.FileId) == 0;
    } else {
        BY_HANDLE_FILE_INFORMATION ja{}, jb{};
        same = ::GetFileInformationByHandle(ha, &ja) && ::GetFileInformationByHandle(hb, &jb) &&
               ja.dwVolumeSerialNumber == jb.dwVolumeSerialNumber &&
               ja.nFileIndexHigh == jb.nFileIndexHigh && ja.nFileIndexLow == jb.nFileIndexLow;
    }
    ::CloseHandle(ha);
    ::CloseHandle(hb);
    return same;
}

// physicallyReachesAutomount on Windows: a symbolic link inside an allowed
// folder may name a share ("\\host\share"), and opening the path through it
// is an SMB connection carrying the user's NTLM credentials. Each link is
// read, never followed, and a share is refused before anything opens it.
bool reachesShareThroughLinks(const std::string& p, const std::filesystem::path& inside)
{
    const auto split = [](const std::string& s) {
        std::vector<std::string> parts;
        std::size_t i = 0;
        while (i < s.size()) {
            while (i < s.size() && (s[i] == '/' || s[i] == '\\')) ++i;
            const std::size_t start = i;
            while (i < s.size() && s[i] != '/' && s[i] != '\\') ++i;
            if (i > start) parts.push_back(s.substr(start, i - start));
        }
        return parts;
    };
    const auto driveRooted = [](const std::string& s) {
        return s.size() >= 3 && ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) &&
               s[1] == ':' && (s[2] == '\\' || s[2] == '/');
    };
    const auto folded = [](std::string s) {
        for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        return s;
    };
    const auto join = [](const std::vector<std::string>& parts) {   // parts[0] is the root
        std::string s = parts[0];
        for (std::size_t i = 1; i < parts.size(); ++i) s += "\\" + parts[i];
        return parts.size() == 1 ? s + "\\" : s;
    };
    // A share or a device spelling is the text screen's business, a
    // relative path the caller's to resolve first.
    if (!driveRooted(p)) return false;
    // Win32 normalises the TEXT before the system follows any link: "." and
    // ".." folded (a POSIX kernel walks ".." physically), a segment ending in
    // one period loses it, the last one loses its trailing periods and
    // spaces. [B] Microsoft Learn, "File path formats on Windows systems",
    // § Path normalization: every path handed to a Windows API goes through
    // GetFullPathName, which does exactly that, and only a path starting
    // "\\?\" skips it. So the walk starts from GetFullPathNameW's answer and
    // looks every prefix up under "\\?\" (literal), as the system looks up
    // the NT name a link hands it: "C:\Data\evil.\x" opens "evil" whether
    // C:\Data is a folder or a volume mounted there.
    // UTF-16 -> UTF-8; false on a lone surrogate, a name no walk could spell.
    const auto narrow = [](const std::wstring& wide, std::string& out) {
        const int width = static_cast<int>(wide.size());
        const int bytes = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), width,
                                                nullptr, 0, nullptr, nullptr);
        if (bytes <= 0) return false;
        out.assign(static_cast<std::size_t>(bytes), '\0');
        return ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), width,
                                     &out[0], bytes, nullptr, nullptr) == bytes;
    };
    std::string given;
    {
        const std::wstring spelled = pom2::fsPath(p).wstring();
        const DWORD need = ::GetFullPathNameW(spelled.c_str(), 0, nullptr, nullptr);
        if (need == 0) return true;            // not a name Windows would open: refused
        std::wstring full(need, L'\0');
        const DWORD got = ::GetFullPathNameW(spelled.c_str(), need, &full[0], nullptr);
        if (got == 0 || got >= need) return true;
        full.resize(got);
        if (!narrow(full, given)) return true;
    }
    // "C:\x\CON" comes back "\\.\CON" before Windows 11: a device, no share.
    if (!driveRooted(given)) return false;
    const auto literal = [&](const std::vector<std::string>& parts) {
        const std::string joined = join(parts);
        return pom2::fsPath(joined.compare(0, 4, "\\\\?\\") == 0 ? joined : "\\\\?\\" + joined).wstring();
    };
    std::vector<std::string> resolved{given.substr(0, 2)};
    const std::vector<std::string> tail = split(given.substr(2));
    std::vector<std::string> rest(tail.rbegin(), tail.rend());     // next at the back
    // A working directory reached through a link to a share is the user's
    // own choice (Windows keeps the spelling it was entered by): that link
    // is not refused for a path on the way to it, or below it. Given in the
    // share's own spelling instead (a canonical form, "\\nas\dev\proj" or
    // "\\?\UNC\nas\dev\proj", as the Debugger passes its map's folder), it
    // spares a link to that share: host, share and the folders in common.
    std::vector<std::string> cwd, shareCwd;
    if (!inside.empty()) {
        std::string root = pom2::utf8(inside.lexically_normal());
        // A canonical form may come back literal, "\\?\C:\dev": [B]
        // Microsoft Learn, GetFinalPathNameByHandleW, whose answer is a
        // "\\?\" name and on which a standard library's canonical() may
        // stop. The same folder as "C:\dev".
        if (root.size() >= 7 && root.compare(0, 4, "\\\\?\\") == 0 && driveRooted(root.substr(4)))
            root.erase(0, 4);
        if (driveRooted(root)) {
            cwd = split(root.substr(2));
            cwd.insert(cwd.begin(), root.substr(0, 2));
        } else if (folded(root.substr(0, 8)) == "\\\\?\\unc\\") {
            shareCwd = split(root.substr(8));
        } else if (root.size() > 2 && root[0] == '\\' && root[1] == '\\' && root[2] != '?' && root[2] != '.') {
            shareCwd = split(root.substr(2));
        }
    }
    const auto onTheShareOfCwd = [&](const std::string& uncTail) {   // "host\share\…"
        const std::vector<std::string> share = split(uncTail);
        const std::size_t n = (std::min)(share.size(), shareCwd.size());
        if (n < 2) return false;                // a host and a share at least
        for (std::size_t i = 0; i < n; ++i)
            if (folded(share[i]) != folded(shareCwd[i])) return false;
        return true;
    };
    const auto onTheWayToCwd = [&](const std::vector<std::string>& at) {
        if (at.size() > cwd.size()) return false;
        for (std::size_t i = 0; i < at.size(); ++i)
            if (folded(at[i]) != folded(cwd[i])) return false;
        return true;
    };
    bool walking = true;                        // false past a missing component
    int links = 0;
    while (!rest.empty()) {
        std::string part = std::move(rest.back());
        rest.pop_back();
        if (part == ".") continue;
        if (part == "..") { if (resolved.size() > 1) resolved.pop_back(); continue; }
        resolved.push_back(std::move(part));
        if (!walking) continue;
        const std::wstring here = literal(resolved);
        const DWORD attributes = ::GetFileAttributesW(here.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) { walking = false; continue; }
        if (!(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        std::wstring wide;
        bool relative = false;
        const WinLink link = readWinLink(here, wide, relative);
        if (link == WinLink::None) continue;
        // A link that cannot be read would be followed blind: refused.
        if (link == WinLink::Unreadable || ++links > 40) return true;
        // A NUL or a lone surrogate: a name no walk could spell, refused.
        if (wide.find(L'\0') != std::wstring::npos) return true;
        std::string target;
        if (!narrow(wide, target)) return true;
        // The names are compared folded, then the entries themselves: in a
        // folder made case-sensitive (fsutil file setCaseSensitiveInfo,
        // Windows 10 1803+), "PROJ" beside the working directory's "proj"
        // is another entry, perhaps a link someone planted to a share.
        const bool cwdLink = onTheWayToCwd(resolved) &&
            sameWinEntry(here, literal(std::vector<std::string>(
                cwd.begin(), cwd.begin() + static_cast<std::ptrdiff_t>(resolved.size()))));
        resolved.pop_back();
        if (relative) {
            // "..\x" or "\x" from the link's folder; never a drive or a share.
            if (target.find(':') != std::string::npos) return true;
            if (target[0] == '\\' || target[0] == '/') resolved.resize(1);
        } else {
            // An NT name: "\??\C:\…" and "\??\Volume{…}\…" are local,
            // "\??\UNC\host\share\…" is a share. Any other ("\Device\Mup\…")
            // is not a form Windows writes, and is refused.
            if (target.compare(0, 4, "\\??\\") != 0) return true;
            target.erase(0, 4);
            if (folded(target.substr(0, 4)) == "unc\\") return !cwdLink && !onTheShareOfCwd(target.substr(4));
            if (driveRooted(target)) {
                resolved.assign(1, target.substr(0, 2));
                target.erase(0, 2);
            } else if (folded(target.substr(0, 7)) == "volume{") {
                const std::size_t end = (std::min)(target.find('\\'), target.size());
                resolved.assign(1, "\\\\?\\" + target.substr(0, end));
                target.erase(0, end);
            } else {
                return true;
            }
        }
        const std::vector<std::string> spliced = split(target);
        rest.insert(rest.end(), spliced.rbegin(), spliced.rend());
    }
    return false;
}
}  // namespace
#endif

#ifndef _WIN32
namespace {
// How a walk of a POSIX path ended. Unresolved: a component before the last
// could not be looked up from the directory the walk stood in, so what the
// kernel's own lookup of the text will reach there is not known.
enum class PosixWalk { Local, Network, Unresolved };

// The longest link target the walk reads: [B] Linux PATH_MAX is 4096 and
// macOS's 1024, and neither kernel follows a longer one; this leaves room.
constexpr std::size_t kMaxLinkBytes = 64 * 1024;

// A directory the walk stands in, closed when it moves on.
class WalkDir {
public:
    explicit WalkDir(int fd) : fd_(fd) {}
    ~WalkDir() { if (fd_ >= 0) ::close(fd_); }
    WalkDir(const WalkDir&) = delete;
    WalkDir& operator=(const WalkDir&) = delete;
    int get() const { return fd_; }
    void reset(int fd) { if (fd_ >= 0) ::close(fd_); fd_ = fd; }
private:
    int fd_;
};

// Opened to search, not to read, where the system can: a folder the user
// may cross but not list is crossed, as the kernel crosses it. [B] open(2):
// macOS O_SEARCH "open directory for searching"; Linux O_PATH needs no read
// permission and its descriptor serves openat, fstatat and readlinkat.
#if defined(__APPLE__) && defined(O_SEARCH)
constexpr int kWalkOpen = O_SEARCH | O_NOFOLLOW | O_CLOEXEC;
#elif defined(__linux__) && defined(O_PATH)
constexpr int kWalkOpen = O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#else
constexpr int kWalkOpen = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#endif

#ifdef __APPLE__
// True when looking a name up in `dir` may make the automounter mount
// whatever host that name says. Judged from the mount the kernel stands in,
// however the path that led there was spelt.
//
// [A] Measured on macOS 15 (Darwin 24.6): fstatfs on the auto_home
// directory reads f_fstypename "autofs" and f_mntfromname "map auto_home";
// opening that directory and reading its statistics mounted nothing (the
// mount table was unchanged), and a lookup in it of a name the map does not
// hold failed with ENOENT. [B] Apple's automount.c (apple-oss-distributions/
// autofs, main): an autofs mount whose f_mntfromname is "subtrigger" or
// begins "triggered" sits under a map entry that was already looked up, so
// the host below it was chosen before the walk got there.
// [F] Assumed, not observed: the other maps POM2 lets through ("-fstab",
// "-static") read "map -fstab" and "map -static" the way auto_home reads.
// Every other autofs mount refuses — the -hosts map behind /net, which
// mounts any host it is asked for, is the one this exists for, and an
// unknown map refuses too: a wrong guess here refuses a lookup, it never
// lets one through. Settled by: uncomment /net in /etc/auto_master, run
// `sudo automount -vc`, and print f_mntfromname for /net and /Network/Servers.
bool autofsMountsByName(int dir)
{
    struct statfs fs {};
    if (::fstatfs(dir, &fs) != 0) return true;
    if (std::strcmp(fs.f_fstypename, "autofs") != 0) return false;
    const char* from = fs.f_mntfromname;
    if (std::strcmp(from, "subtrigger") == 0 || std::strncmp(from, "triggered", 9) == 0) return false;
    for (const char* map : {"map auto_home", "map -fstab", "map -static"})
        if (std::strcmp(from, map) == 0) return false;
    return true;
}
#endif

#ifdef POM2_WALK_LINUX
// [B] statfs(2), Linux man-pages: the f_type of an autofs mount.
constexpr unsigned long kAutofsSuperMagic = 0x0187UL;

// The Linux half of the walk's question — "may a lookup in this directory
// make the automounter dial whatever host the name says?" — answered from
// the mount the directory belongs to, as the kernel has it, however the path
// got there (a bind mount of /net under another name, a -hosts map mounted
// at /nfs, a symlink to either). statfs alone cannot answer: every autofs
// mount has the one f_type, and an indirect map of NFS home folders is as
// legitimate as the -hosts map is dangerous. /proc/self/mountinfo names the
// map (readMountinfoLine), so a directory is matched to its mount by st_dev.
//
// No call here can block on the file systems the walk avoids:
//   * reading /proc/self/mountinfo prints the kernel's mount table: [B]
//     Linux fs/proc_namespace.c, show_mountinfo @ 693c2e04, prints fields
//     of the mount and superblock held in memory, then each file system's
//     show_options hook — autofs's prints its own fields, NFS's
//     (fs/nfs/super.c, nfs_show_options) its mount options and the
//     server's address as already known; neither asks a daemon or a server;
//   * fstat on a descriptor walks no path, so it triggers no mount; on an
//     autofs directory the kernel answers it (generic attributes), not the
//     daemon; on any other file system it repeats the attribute read the
//     walk's own fstatat/openat of that entry made a moment before (on NFS
//     a server the user mounted, which those calls already asked);
//   * the stat of a program map's file (readMountinfoLine) reads the
//     automounter's own configuration, which it reads at every lookup.
// fstatfs, which on NFS asks the server, is used only when /proc is not
// mounted — and then every autofs mount refuses, the maps being unknown.
class LinuxMounts {
public:
    enum class Lookup { Local, Dials, Unknown };

    // What a lookup made in `dir` may do.
    Lookup lookupIn(int dir)
    {
        if (reads_ == 0) load();
        if (!readable_) {
            struct statfs info {};
            if (::fstatfs(dir, &info) != 0) return Lookup::Unknown;
            return static_cast<unsigned long>(info.f_type) == kAutofsSuperMagic ? Lookup::Dials
                                                                                : Lookup::Local;
        }
        struct stat st {};
        if (::fstat(dir, &st) != 0) return Lookup::Unknown;
        bool known = false;
        const LinuxMountKind kind = kindOf(st.st_dev, known);
        if (!known) return Lookup::Unknown;
        return kind == LinuxMountKind::AnyHost ? Lookup::Dials : Lookup::Local;
    }

    // True for a file on procfs: its symlinks with an absolute target
    // (/proc/<pid>/root, cwd, exe, fd/<n>) are "magic": the kernel follows
    // the object they name — in another mount namespace, possibly — and
    // never the text readlink returns. Its plain links ("self", "mounts")
    // have relative targets.
    bool onProc(dev_t dev)
    {
        if (reads_ == 0) load();
        bool known = false;
        return readable_ && kindOf(dev, known) == LinuxMountKind::Proc;
    }

private:
    struct Mount {
        unsigned long devMajor;
        unsigned long devMinor;
        LinuxMountKind kind;
    };
    // A mount the table did not list yet (a submount the walk itself made
    // the automounter add) sends the walk back to the table, at most this
    // many times per walk; a device a fresh table does not list is no mount
    // at all of this namespace's autofs or procfs (a btrfs subvolume's own
    // device, say).
    static constexpr int kMaxReads = 16;

    void load()
    {
        ++reads_;
        mounts_.clear();
        readable_ = false;
        const int fd = ::open("/proc/self/mountinfo", O_RDONLY | O_CLOEXEC);
        if (fd < 0) return;
        std::string text;
        char chunk[16384];
        for (;;) {
            const ssize_t n = ::read(fd, chunk, sizeof chunk);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) { ::close(fd); return; }
            if (n == 0) break;
            text.append(chunk, static_cast<std::size_t>(n));
            if (text.size() > (std::size_t(8) << 20)) { ::close(fd); return; }
        }
        ::close(fd);
        std::size_t start = 0;
        while (start < text.size()) {
            std::size_t end = text.find('\n', start);
            if (end == std::string::npos) end = text.size();
            Mount m{0, 0, LinuxMountKind::Other};
            if (readMountinfoLine(text.substr(start, end - start), m.devMajor, m.devMinor, m.kind))
                mounts_.push_back(m);
            start = end + 1;
        }
        readable_ = !mounts_.empty();
    }

    LinuxMountKind kindOf(dev_t dev, bool& known)
    {
        const auto listed = [&](LinuxMountKind& out) {
            const unsigned long maj = major(dev), mnr = minor(dev);
            for (const Mount& m : mounts_)
                if (m.devMajor == maj && m.devMinor == mnr) { out = m.kind; return true; }
            return false;
        };
        LinuxMountKind kind = LinuxMountKind::Other;
        known = true;
        if (listed(kind)) return kind;
        if (std::find(unlisted_.begin(), unlisted_.end(), dev) != unlisted_.end()) return kind;
        if (reads_ >= kMaxReads) { known = false; return kind; }
        load();
        if (!readable_) { known = false; return kind; }
        if (listed(kind)) return kind;
        unlisted_.push_back(dev);
        return kind;
    }

    std::vector<Mount> mounts_;
    std::vector<dev_t> unlisted_;
    int reads_ = 0;
    bool readable_ = false;
};
#endif

// physicallyReachesAutomount on a POSIX host, which tells a missing path
// from a network one for unfollowedHostPathReason.
//
// The path is walked the way the kernel walks it, from descriptors: each
// component is looked up in the directory the walk stands in (fstatat,
// without following), a symlink is read (readlinkat) and its text spliced
// in, a directory is opened with O_NOFOLLOW, ".." is taken from the
// directory itself. None of these mounts anything, and before each lookup
// the directory's own file system is asked whether a lookup there is one
// the automounter answers by dialling the host it names (macOS: the autofs
// map fstatfs names; Linux: the map /proc/self/mountinfo names for the
// directory's device, LinuxMounts). Two
// consequences end the game of spellings: a spelling the kernel reads as
// the automounter's however it is written (a U+017F long s for the s of
// "/System" on a case-insensitive volume) is stopped by where it lands; and a
// spelling the kernel reads differently from a lookup made from a
// descriptor is refused, because a component before the last that the walk
// cannot look up is Unresolved, never skipped. [A] Measured on macOS 15:
// "/.nofollow", "/.resolve" and "/.vol" are empty directories to a lookup
// from the root's descriptor (".nofollow" then "System": ENOENT), while
// namei reads the same text as one path string as a prefix ("/.nofollow/
// Users" is /Users). A missing component before the last also makes the
// kernel's lookup of a plain path fail there, so nothing openable is lost.
//
// On Linux a symlink on procfs whose target is absolute is not spliced: it
// is a "magic" link (/proc/<pid>/root, cwd, fd/<n>), which the kernel follows
// to the object, perhaps in another mount namespace, never to its text; such
// a path is Unresolved.
//
// The text screen stays first: "/net/<host>" by name is refused before any
// lookup. `inside`: a working directory already below the automounter — a
// lookup its own path makes is mounted already.
PosixWalk walkPosixPath(const std::string& p, const std::filesystem::path& inside)
{
#ifdef __EMSCRIPTEN__
    (void)inside;
    (void)p;
    (void)kWalkOpen;
    (void)kMaxLinkBytes;
    return PosixWalk::Local;      // a browser's file system has no automounter
#else
    if (p.empty() || p[0] != '/') return PosixWalk::Local;
    // A working directory already on a host under /net is mounted: walking
    // its ancestors or below it dials no one new. /net itself names no host.
    // Compared past the /net prefix, so its two macOS spellings ("/net",
    // "/System/Volumes/Data/net") name the same host.
    std::vector<std::string> allowed;           // the host and below
#if defined(__APPLE__) || defined(POM2_WALK_LINUX)
    std::vector<std::string> cwd;               // the whole directory, one /net spelling
#endif
    if (!inside.empty()) {
        const std::string root = pom2::utf8(inside.lexically_normal());
        if (!root.empty() && root[0] == '/') {
            const std::vector<std::string> parts = pathComponents(root);
            const std::size_t depth = automountNetDepth(parts);
            if (depth && parts.size() > depth)
                allowed.assign(parts.begin() + static_cast<std::ptrdiff_t>(depth), parts.end());
#if defined(__APPLE__) || defined(POM2_WALK_LINUX)
            cwd = oneNetSpelling(parts);
#endif
        }
    }
    const auto permitted = [&](const std::vector<std::string>& at, std::size_t depth) {
        if (allowed.empty()) return false;
        const auto tail = at.begin() + static_cast<std::ptrdiff_t>(depth);
        const std::size_t n = std::min(at.size() - depth, allowed.size());
        return std::equal(tail, tail + static_cast<std::ptrdiff_t>(n), allowed.begin());
    };
#if defined(__APPLE__) || defined(POM2_WALK_LINUX)
    // A lookup the working directory's own path makes (the name is the
    // next component of that path): it is mounted, and it is the user's.
    const auto onCwdPath = [&](const std::vector<std::string>& at) {
        const std::vector<std::string> here = oneNetSpelling(at);
        return here.size() <= cwd.size() && std::equal(here.begin(), here.end(), cwd.begin());
    };
#endif
#ifdef POM2_WALK_LINUX
    LinuxMounts mounts;                         // the table, read at the first lookup
#endif
    WalkDir dir(::open("/", kWalkOpen));
    if (dir.get() < 0) return PosixWalk::Unresolved;
    std::vector<std::string> resolved;          // physical: no symlink in it
    const std::vector<std::string> given = pathComponents(p);
    std::vector<std::string> rest(given.rbegin(), given.rend());   // next at the back
    int links = 0;
    std::vector<char> linkText;                 // kMaxLinkBytes + 1, at the first link
    while (!rest.empty()) {
        std::string part = std::move(rest.back());
        rest.pop_back();
        if (part == ".") continue;
        if (part == "..") {
            if (resolved.empty()) continue;     // "/.." is "/"
            const int up = ::openat(dir.get(), "..", kWalkOpen);
            if (up < 0) return PosixWalk::Unresolved;
            dir.reset(up);
            resolved.pop_back();
            continue;
        }
        resolved.push_back(std::move(part));
        // Before the lookup: looking "host" up in /net is what makes autofs dial.
        const std::size_t depth = automountNetDepth(resolved);
        if (depth && !permitted(resolved, depth)) return PosixWalk::Network;
#ifdef __APPLE__
        if (autofsMountsByName(dir.get()) && !onCwdPath(resolved)) return PosixWalk::Network;
#elif defined(POM2_WALK_LINUX)
        if (!onCwdPath(resolved)) {
            switch (mounts.lookupIn(dir.get())) {
            case LinuxMounts::Lookup::Dials:   return PosixWalk::Network;
            case LinuxMounts::Lookup::Unknown: return PosixWalk::Unresolved;
            case LinuxMounts::Lookup::Local:   break;
            }
        }
#endif
        const std::string name = resolved.back();
        struct stat st {};
        if (::fstatat(dir.get(), name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0)
            // A missing LAST component is a file about to be made.
            return rest.empty() ? PosixWalk::Local : PosixWalk::Unresolved;
        if (S_ISLNK(st.st_mode)) {
            // The kernel gives up first (ELOOP: 40 on Linux, 32 on macOS),
            // so nothing past this many links is ever opened.
            if (++links > 40) return PosixWalk::Local;
            // A fixed buffer, whatever st_size says: a FUSE or network file
            // system may report any size for a link, and the walk runs on
            // the UI thread. A target that does not fit is Unresolved; the
            // kernel itself follows none longer than PATH_MAX.
            if (linkText.empty()) linkText.resize(kMaxLinkBytes + 1);
            const ssize_t n = ::readlinkat(dir.get(), name.c_str(), linkText.data(), linkText.size());
            if (n <= 0 || static_cast<std::size_t>(n) > kMaxLinkBytes) return PosixWalk::Unresolved;
            const std::string target(linkText.data(), static_cast<std::size_t>(n));
#ifdef POM2_WALK_LINUX
            if (target[0] == '/' && mounts.onProc(st.st_dev)) return PosixWalk::Unresolved;
#endif
            resolved.pop_back();
            if (target[0] == '/') {
                dir.reset(::open("/", kWalkOpen));
                if (dir.get() < 0) return PosixWalk::Unresolved;
                resolved.clear();
            }
            const std::vector<std::string> spliced = pathComponents(target);
            rest.insert(rest.end(), spliced.rbegin(), spliced.rend());
            continue;
        }
        if (rest.empty()) return PosixWalk::Local;      // nothing is looked up in the last one
        if (!S_ISDIR(st.st_mode)) return PosixWalk::Unresolved;
        const int next = ::openat(dir.get(), name.c_str(), kWalkOpen);
        if (next < 0) return PosixWalk::Unresolved;
        dir.reset(next);
    }
    return PosixWalk::Local;
#endif
}
}  // namespace
#endif

#ifdef POM2_WALK_LINUX
// [B] Linux fs/proc_namespace.c, show_mountinfo @ 693c2e04 (and
// proc_pid_mountinfo(5)): one mount per line, fields separated by a space —
// mount ID, parent ID, "major:minor" (the st_dev of every file on that
// mount's file system), root, mount point, mount options, zero or more
// optional fields, a "-", then file system type, mount source and super
// options. Space, tab, newline and backslash are written as "\ooo" octal.
//
// What makes an autofs mount one whose lookups dial any host:
//   [B] auto.master(5), autofs 5.1.9: "If "-hosts" is given as the map then
//       accessing a key under the mount point which corresponds to a
//       hostname will allow access to the exports of that host"; and a
//       program map "is an executable program, which is passed a key"
//       — what it mounts is computed from the name looked up (the
//       auto.net and auto.smb maps autofs ships do it for any host).
//   [C] autofs 5.1.9 daemon/indirect.c, do_mount_autofs_indirect: the
//       mount source is the literal "-hosts" for the hosts map, otherwise
//       the map's name (an absolute file name for a program map) with no
//       "type:" prefix — so a program map is told by its file, as the
//       daemon tells it when no type is given: [C] daemon/lookup.c,
//       read_file_source_instance, a regular map file with the owner's
//       execute bit (S_IEXEC) is a program, otherwise a file.
//   [B] Linux fs/autofs/inode.c, autofs_show_options @ 693c2e04: the super
//       options end ",indirect", ",direct" or ",offset". Only an INDIRECT
//       mount looks the next name up as a key. A direct mount is a single
//       trigger the administrator named; an offset mount sits under a host
//       already chosen (/net/<host>/<export>).
// [F] Not recognised, and let through: a file, NIS or LDAP map whose
//     wildcard entry puts the key in the host position ("* &:/export"), and
//     an amd-format map of type host. Settled by: reading the map, which
//     is the automounter's business, not a path check's.
namespace {
// True when /etc/nsswitch.conf lets the automounter read maps from a
// directory service (nis, ldap, sss…) as well as files. [C] autofs 5.1.9
// lib/nss_parse.y: no "automount:" line means "files"; an action ("[…]")
// is no source.
bool automountReadsBeyondFiles()
{
    const int fd = ::open("/etc/nsswitch.conf", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    std::string text;
    char chunk[4096];
    for (;;) {
        const ssize_t n = ::read(fd, chunk, sizeof chunk);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0 || text.size() > 65536) break;
        text.append(chunk, static_cast<std::size_t>(n));
    }
    ::close(fd);
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        line.erase(0, line.find_first_not_of(" \t"));
        if (line.compare(0, 10, "automount:") != 0) continue;
        line.erase(0, 10);
        if (const std::size_t hash = line.find('#'); hash != std::string::npos) line.erase(hash);
        bool action = false;
        std::size_t i = 0;
        while (i < line.size()) {
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
            const std::size_t start = i;
            while (i < line.size() && line[i] != ' ' && line[i] != '\t') ++i;
            if (i == start) continue;
            const std::string word = line.substr(start, i - start);
            if (word.front() == '[') action = true;
            if (!action && word != "files") return true;
            if (word.back() == ']') action = false;
        }
        return false;
    }
    return false;
}
}  // namespace

// The map an indirect autofs mount names (its mount source), and whether
// looking a name up there mounts whatever that name says.
//   * "-hosts": yes (above).
//   * A map file — absolute, or a bare name the automounter looks for in
//     its map directory ([C] autofs 5.1.9 daemon/lookup.c, find_map_path:
//     AUTOFS_MAP_DIR, which aclocal.m4 AF_MAP_D sets to /etc/autofs, else
//     /etc): yes when it is a program, the owner's execute bit set
//     (read_file_source_instance), no when it is a file of entries.
//   * A bare name found in no map directory comes from a directory service
//     when nsswitch.conf names one (a map of entries, never a program): no.
//     When it names files only, the automounter read a file this process
//     cannot see (a sandbox with its own /etc): YES — unknown refuses. The
//     cost: a home-folder map in such a sandbox refuses lookups too, as it
//     does when an LDAP map is named with a "type:" prefix while nsswitch
//     says files only. [F] Not seen on a real system, inferred from the
//     daemon's source; a wrong guess refuses, it never lets through.
//   * A name with "=" (an LDAP distinguished name) or starting "//" (a
//     server): a directory-service map: no.
//   * Any other spelling, or an absolute file that cannot be read: yes.
bool automountMapTakesAnyName(const std::string& source)
{
    if (source == "-hosts") return true;
    if (source.find('=') != std::string::npos || source.compare(0, 2, "//") == 0) return false;
    struct stat st {};
    const auto isFile = [&](const std::string& file) {
        return ::stat(file.c_str(), &st) == 0 && S_ISREG(st.st_mode);
    };
    if (!source.empty() && source[0] == '/')
        return !isFile(source) || (st.st_mode & S_IXUSR) != 0;
    if (source.empty() || source.find('/') != std::string::npos) return true;
    for (const char* directory : {"/etc/autofs/", "/etc/"})
        if (isFile(directory + source)) return (st.st_mode & S_IXUSR) != 0;
    return !automountReadsBeyondFiles();
}

bool readMountinfoLine(const std::string& line, unsigned long& devMajor,
                       unsigned long& devMinor, LinuxMountKind& kind)
{
    std::vector<std::string> fields;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && line[i] == ' ') ++i;
        const std::size_t start = i;
        while (i < line.size() && line[i] != ' ') ++i;
        if (i > start) fields.push_back(line.substr(start, i - start));
    }
    std::size_t dash = 6;
    while (dash < fields.size() && fields[dash] != "-") ++dash;
    if (dash + 3 >= fields.size()) return false;   // no "-", or a field missing after it
    // "major:minor", decimal.
    const std::string& device = fields[2];
    const std::size_t colon = device.find(':');
    if (colon == std::string::npos) return false;
    const auto number = [](const std::string& s, unsigned long& out) {
        if (s.empty() || s.size() > 9) return false;
        out = 0;
        for (const char c : s) {
            if (c < '0' || c > '9') return false;
            out = out * 10 + static_cast<unsigned long>(c - '0');
        }
        return true;
    };
    unsigned long maj = 0, mnr = 0;
    if (!number(device.substr(0, colon), maj) || !number(device.substr(colon + 1), mnr)) return false;
    const std::string& type = fields[dash + 1];
    std::string source;
    {
        const std::string& raw = fields[dash + 2];
        const auto octal = [](char c) { return c >= '0' && c <= '7'; };
        for (std::size_t k = 0; k < raw.size(); ++k) {
            if (raw[k] == '\\' && k + 3 < raw.size() &&
                octal(raw[k + 1]) && octal(raw[k + 2]) && octal(raw[k + 3])) {
                source += static_cast<char>(((raw[k + 1] - '0') << 6) | ((raw[k + 2] - '0') << 3) | (raw[k + 3] - '0'));
                k += 3;
            } else {
                source += raw[k];
            }
        }
    }
    const std::string& options = fields[dash + 3];
    const auto hasOption = [&](const char* name) {
        std::size_t at = 0;
        while (at <= options.size()) {
            std::size_t end = options.find(',', at);
            if (end == std::string::npos) end = options.size();
            if (options.compare(at, end - at, name) == 0) return true;
            at = end + 1;
        }
        return false;
    };
    kind = LinuxMountKind::Other;
    if (type == "proc")
        kind = LinuxMountKind::Proc;
    else if (type == "autofs" && hasOption("indirect") && automountMapTakesAnyName(source))
        kind = LinuxMountKind::AnyHost;
    // [B] smbnetfs 0.6.3 README: "you can access any computer in the world
    // by "cd mountpoint/ip-addr""; [B] afuse 0.5.0 README: a directory
    // "accessed and not already automounted" is mounted by the template
    // command, with the name looked up (sshfs %r:/). The walk's own lookup
    // would be that access. [C] libfuse lib/helper.c, add_default_subtype @
    // a007dfb1 (and fuse-2_9_bugfix): the type reads "fuse." + the
    // program's name. [F] Run under another name, or with -o fsname= or
    // -o subtype=, such a daemon is not recognised; other FUSE automounters
    // are not listed.
    else if (type == "fuse.smbnetfs" || type == "fuse.afuse")
        kind = LinuxMountKind::AnyHost;
    devMajor = maj;
    devMinor = mnr;
    return true;
}
#endif

bool physicallyReachesAutomount(const std::string& p, const std::filesystem::path& inside)
{
#ifdef _WIN32
    // Text that is not UTF-8 is refused: fsPath would read it as
    // Windows-1252 (Utf8Path.h) and the walk would judge another name than
    // the one given. Anything else that throws (an allocation) refuses too.
    if (!wellFormedUtf8(p)) return true;
    try { return reachesShareThroughLinks(p, inside); }
    catch (const std::exception&) { return true; }
#else
    return walkPosixPath(p, inside) != PosixWalk::Local;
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

std::string unfollowedHostPathTextReason(const std::string& p)
{
    switch (hostPathShapeHere(p)) {
    case HostPathShape::Native:   return {};
    case HostPathShape::Network:  return "is a network path; it was not opened";
    case HostPathShape::Foreign:
    case HostPathShape::Relative: break;
    }
    return "is not a path on this computer";
}

std::string unfollowedHostPathReason(const std::string& p)
{
    std::string why = unfollowedHostPathTextReason(p);
    if (!why.empty()) return why;
    // The text is local; its symlinks may not be ("/var/run/../net/h").
#ifdef _WIN32
    if (physicallyReachesAutomount(p)) return "is a network path; it was not opened";
#else
    switch (walkPosixPath(p, {})) {
    case PosixWalk::Network:    return "is a network path; it was not opened";
    // A folder on the way is not there (an unplugged volume, most often).
    case PosixWalk::Unresolved: return "is missing";
    case PosixWalk::Local:      break;
    }
#endif
    return {};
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
#ifndef _WIN32
    // Compared past the /net prefix, as the walk compares: a map loaded from
    // "/net/host/u" whose rows name "/System/Volumes/Data/net/host/u/…" (a
    // canonical path's spelling on a Mac) stays on that host.
    const std::vector<std::string> r = oneNetSpelling(pathComponents(pom2::utf8(root)));
    const std::vector<std::string> q = oneNetSpelling(pathComponents(pom2::utf8(full)));
    return q.size() < r.size() || !std::equal(r.begin(), r.end(), q.begin());
#else
    // Windows names are case-insensitive: "\\SERVER\Share\dir" and
    // "\\server\share\DIR\x" are one folder. ASCII is folded; another
    // difference in case reads as another folder, which only refuses.
    const auto same = [](const fs::path& a, const fs::path& b) {
        std::string x = pom2::utf8(a), y = pom2::utf8(b);
        if (x.size() != y.size()) return false;
        for (std::size_t i = 0; i < x.size(); ++i) {
            char c = x[i], d = y[i];
            if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
            if (d >= 'A' && d <= 'Z') d = char(d - 'A' + 'a');
            if (c == '/') c = '\\';
            if (d == '/') d = '\\';
            if (c != d) return false;
        }
        return true;
    };
    auto r = root.begin(), q = full.begin();
    for (; r != root.end(); ++r, ++q)
        if (q == full.end() || !same(*r, *q)) return true;
    return false;
#endif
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
                       std::vector<std::string>& kept, bool screened,
                       std::vector<std::string>* opened)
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
        const auto file = pom2::fsPath(entry.path);
        if (!std::filesystem::is_regular_file(file, ec)) {
            kept.push_back(keeps + entry.path + " is missing");
            continue;
        }
        std::string error;
        if (!mountSessionDrive(ctrl, entry.slot, entry.drive, entry.path, error)) {
            kept.push_back(keeps + error);
            continue;
        }
        // Named every time, before the machine runs on it: the file is now
        // an ordinary writable mount, and the path came from the session —
        // data anyone can hand over (bug hunt 2026-12-22, round 3).
        const std::string note = name + " reopened " + entry.path +
                                 " (the guest's writes go to that file)";
        pom2::log().info("Session", note);
        if (opened) opened->push_back(note);
        ++reopened;
    }
    return reopened;
}

}
