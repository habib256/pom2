// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// MediaRescue — the last copy of a disk that could not be saved.
//
// While the program runs, a save that fails keeps the guest's writes in
// memory and retries (MediaAutosave.h, Block512Backing_WriteBack.cpp): the
// disk stays dirty, the status says so, nothing is lost. That stops being
// true the moment the medium is DESTROYED — the quit, the libretro core's
// unload, an SDK `Core` going away, a headless run ending. Each owner tries
// one last save there; when that save failed too (a full volume, a
// read-only folder or file, a hard-disk image that is gone — refused by
// policy, Block512Backing.cpp; a floppy's is written again whole since
// 2026-12-17 —, on Windows a file another program holds without delete
// sharing), the process used to exit with one log line, and the guest's
// work went with it.
//
// So the last owner of a medium calls the medium's `rescueUnsaved()` after
// its final save. Nothing owed → nothing done (zero cost on a clean quit).
// Owed → the guest's WHOLE disk is written, in the format a diverted save
// already writes for that medium (MediaAutosave.h, "External change"), to:
//
//   1. a sibling of the image, `<name>.guest-<timestamp><ext>` — the
//      diversion's own naming —, or, when that folder cannot take it (it is
//      read-only, the volume is full, it is gone, or the last save found it
//      on another file system than the image, which is still not there:
//      `noteMediaFolderOffVolume`),
//   2. `<fallback>/<name>.guest-<timestamp><ext>`, where the host names the
//      fallback (`setMediaRescueFallbackDir`): the desktop and pom2_headless
//      `<user data>/unsaved-media`, the libretro core its save folder's
//      `pom2/unsaved-media`. An SDK host names none unless it wants one.
//
// Never over an existing file (`writeFileAtomic(…, replaceExisting=false)`,
// an exclusive publish), and never into the image itself, which a rescue
// does not touch. If another rescue claims a name, try the next suffix in
// the same folder. If neither folder works, log both reasons.
//
// The user is told twice: a log line at ERROR level naming the copy, and —
// because a log line at quit is exactly what nobody reads — a line appended
// to the host's notice file (`setMediaRescueNoticeFile`), which the desktop
// reads at its next launch, shows once and deletes
// (UnsavedMediaNotice_ImGui.cpp). It is a file under user data, not a
// setting, so a kiosk session (settings read-only) records it too. Headless
// and libretro have no next launch to show it at: the log (stderr, the
// frontend's log callback) is their notice.
//
// File I/O: called only where a medium is being destroyed — after the CPU
// worker is joined, or by a host thread that owns the machine outright — or
// about to die with the process, the worker stopped: the end of a Windows
// session (`EmulationController::rescueUnsavedMedia`). The
// running program never rescues (its saves keep retrying instead).
//
// Header-only, like MediaAutosave.h: DiskImage.cpp, Disk35Image.cpp and
// Block512Backing.cpp are linked by well over a hundred test targets, and
// none of them should need a new source. Media layer: no ResourcePaths here,
// the host hands the folders in.

#ifndef POM2_MEDIA_RESCUE_H
#define POM2_MEDIA_RESCUE_H

#include "AtomicFileReplace.h"
#include "Logger.h"
#include "PersistentFs.h"
#include "ReadWholeFile.h"
#include "Utf8Path.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

namespace pom2 {

namespace detail {
struct MediaRescueConfig {
    std::mutex  m;
    std::string fallbackDir;   ///< UTF-8; empty: beside the image only
    std::string noticeFile;    ///< UTF-8; empty: the log is the only notice
    /// Folders the last save found off their image's volume
    /// (`noteMediaFolderOffVolume`): a rescue skips them.
    std::unordered_set<std::string> offVolume;
    static MediaRescueConfig& instance() {
        // Leaked: a card can be destroyed while statics are torn down.
        static MediaRescueConfig* c = new MediaRescueConfig;
        return *c;
    }
};

inline std::string rescueBaseName(const std::string& stem)
{
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
    return pom2::stemWithRoom(stem) + ".guest-" + stamp;
}

inline constexpr int kRescueNameLimit = 1000;

inline std::filesystem::path rescueCandidate(const std::filesystem::path& dir,
                                             const std::string& base,
                                             const std::string& ext,
                                             const std::string& suffix, int number)
{
    std::string name = base;
    if (number == kRescueNameLimit) name += "-x";
    else if (number > 1) name += "-" + std::to_string(number);
    return dir / pom2::fsPath(name + ext + suffix);
}

/// Pick a candidate for a caller that must prepare the path before publishing.
inline std::filesystem::path rescueNameIn(const std::filesystem::path& dir,
                                          const std::string& stem,
                                          const std::string& ext,
                                          const std::string& suffix)
{
    namespace fs = std::filesystem;
    const std::string base = rescueBaseName(stem);
    for (int n = 1; n < kRescueNameLimit; ++n) {
        const auto candidate = rescueCandidate(dir, base, ext, suffix, n);
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(candidate, ec))) return candidate;
    }
    return rescueCandidate(dir, base, ext, suffix, kRescueNameLimit);
}

// An empty first field distinguishes the escaped rows from legacy rows, which
// start with the non-empty rescue path.
inline constexpr std::string_view kRescueNoticePrefix = "\tpom2-media-rescue-v2\t";

inline std::string escapeRescuePath(std::string_view path)
{
    std::string out;
    for (char c : path) {
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '\t': out += "\\t"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        default: out += c; break;
        }
    }
    return out;
}

inline bool unescapeRescuePath(std::string_view field, std::string& out)
{
    for (std::size_t i = 0; i < field.size(); ++i) {
        if (field[i] != '\\') {
            out += field[i];
            continue;
        }
        if (++i == field.size()) return false;
        switch (field[i]) {
        case '\\': out += '\\'; break;
        case 't': out += '\t'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        default: return false;
        }
    }
    return true;
}
}  // namespace detail

/// Where a rescue goes when the image's own folder cannot take it (UTF-8;
/// empty: nowhere else). Process-wide; a host sets it once at start-up.
inline void setMediaRescueFallbackDir(const std::string& dir)
{
    auto& c = detail::MediaRescueConfig::instance();
    std::lock_guard<std::mutex> lk(c.m);
    c.fallbackDir = dir;
}
inline std::string mediaRescueFallbackDir()
{
    auto& c = detail::MediaRescueConfig::instance();
    std::lock_guard<std::mutex> lk(c.m);
    return c.fallbackDir;
}

/// A save found `folder` — the one that held an image — on ANOTHER file system
/// than the image (`mediaFolderOnItsVolume`, MediaAutosave.h: a volume that
/// dropped from an empty mount point), or found it back. While it is off, a
/// rescue skips that folder: a copy put there sat on the wrong disk, and hid
/// under the volume once it was mounted again. Keyed by the folder's
/// canonical spelling. A rescue asks for the image once more: back since the
/// last save, it proves the folder good (`mediaImageIsThere`).
namespace detail {
inline std::string rescueFolderKey(const std::filesystem::path& folder)
{
    std::error_code ec;
    const auto canonical = std::filesystem::weakly_canonical(folder, ec);
    return pom2::utf8(ec ? folder : canonical);
}
}  // namespace detail
inline void noteMediaFolderOffVolume(const std::filesystem::path& folder, bool off)
{
    const std::string key = detail::rescueFolderKey(folder);
    auto& c = detail::MediaRescueConfig::instance();
    std::lock_guard<std::mutex> lk(c.m);
    if (off) c.offVolume.insert(key);
    else     c.offVolume.erase(key);
}
inline bool mediaFolderIsOffVolume(const std::filesystem::path& folder)
{
    const std::string key = detail::rescueFolderKey(folder);
    auto& c = detail::MediaRescueConfig::instance();
    std::lock_guard<std::mutex> lk(c.m);
    return c.offVolume.count(key) != 0;
}

/// Something is there under the image's own name, links followed. False for a
/// dangling link and for a name that cannot be looked at: no proof either way.
inline bool mediaImageIsThere(const std::filesystem::path& image)
{
    std::error_code ec;
    return std::filesystem::exists(image, ec) && !ec;
}

/// The file each rescue appends a line to, for the host's next launch to show
/// (UTF-8; empty: none). Process-wide.
inline void setMediaRescueNoticeFile(const std::string& path)
{
    auto& c = detail::MediaRescueConfig::instance();
    std::lock_guard<std::mutex> lk(c.m);
    c.noticeFile = path;
}
inline std::string mediaRescueNoticeFile()
{
    auto& c = detail::MediaRescueConfig::instance();
    std::lock_guard<std::mutex> lk(c.m);
    return c.noticeFile;
}

/// One disk that could not be saved: where the guest's version went, and the
/// image it was meant for.
struct MediaRescueEntry {
    std::string rescue;
    std::string image;
};

/// Append one entry to the notice file (one line, tab-separated). False when
/// no notice file is set or it cannot be written.
inline bool recordMediaRescueNotice(const MediaRescueEntry& entry)
{
    const std::string file = mediaRescueNoticeFile();
    if (file.empty() || entry.rescue.empty()) return false;
    const std::filesystem::path p = pom2::fsPath(file);
    std::error_code ec;
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::app);
    if (!out) return false;
    const std::string line = std::string(detail::kRescueNoticePrefix) +
        detail::escapeRescuePath(entry.rescue) + '\t' + detail::escapeRescuePath(entry.image) + '\n';
    out.write(line.data(), static_cast<std::streamsize>(line.size()));
    out.close();
    return static_cast<bool>(out);
}

namespace detail {
/// Read one notice file whole into `out`. False — and nothing added — when it
/// cannot be read to its end.
inline bool readMediaRescueNotices(const std::filesystem::path& p,
                                   std::vector<MediaRescueEntry>& out)
{
    std::vector<MediaRescueEntry> got;
    {
        std::string text;
        if (readWholeFile(p, text) != FileRead::Ok) return false;
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            MediaRescueEntry e;
            std::string_view fields = line;
            if (fields.substr(0, detail::kRescueNoticePrefix.size()) == detail::kRescueNoticePrefix) {
                fields.remove_prefix(detail::kRescueNoticePrefix.size());
                const auto tab = fields.find('\t');
                if (tab == 0 || tab == std::string_view::npos ||
                    fields.find('\t', tab + 1) != std::string_view::npos ||
                    !detail::unescapeRescuePath(fields.substr(0, tab), e.rescue) ||
                    !detail::unescapeRescuePath(fields.substr(tab + 1), e.image)) continue;
            } else {
                const auto tab = fields.find('\t');
                e.rescue = fields.substr(0, tab);
                if (tab != std::string_view::npos) e.image = fields.substr(tab + 1);
                if (e.rescue.empty()) continue;
            }
            got.push_back(std::move(e));
        }
    }
    for (auto& e : got) out.push_back(std::move(e));
    return true;
}
}  // namespace detail

/// Read the notice file's entries and delete it: what the next launch shows,
/// once. Empty when there is none.
///
/// Taken by RENAME first: a second POM2 on the same user data that appends a
/// line between a read and a remove lost it (the copy stayed on disk,
/// unannounced); after the rename its append makes a new notice file. The
/// name taken to is this call's own, `<notice>.taking-<pid>-<n>`, and every
/// `<notice>.taking…` already there is read too and deleted with it: one left
/// by a POM2 that died between its rename and its remove, or that could not
/// read it — so a notice is never renamed over, never put back over a newer
/// one, and never left where no launch looks (bug hunt 2026-12-22: a single
/// `.taking` name was overwritten by the next take, and the user was never
/// told where a `.guest-` copy went). A file that cannot be read whole stays
/// as it is for the next launch. The worst a race between two launches can do
/// is show an entry twice, never lose one.
inline std::vector<MediaRescueEntry> takeMediaRescueNotices(const std::string& file)
{
    namespace fs = std::filesystem;
    std::vector<MediaRescueEntry> out;
    if (file.empty()) return out;
    const fs::path listed = pom2::fsPath(file);
    const fs::path dir = listed.has_parent_path() ? listed.parent_path() : fs::path(".");
    const fs::path::string_type prefix = (listed.filename() += ".taking").native();
    std::error_code ec;
    fs::path mine;
    if (fs::is_regular_file(listed, ec)) {
        static std::atomic<unsigned long long> counter{0};
#ifdef _WIN32
        const unsigned long pid = static_cast<unsigned long>(GetCurrentProcessId());
#else
        const unsigned long pid = static_cast<unsigned long>(::getpid());
#endif
        mine = listed;
        mine += ".taking-" + std::to_string(pid) + "-" + std::to_string(counter.fetch_add(1) + 1);
        fs::rename(listed, mine, ec);
        if (ec) mine = listed;    // read in place: nothing better to do
    }
    // Leftovers first (older than this take), in name order; this take's last.
    std::vector<fs::path> taken;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& p = it->path();
        std::error_code stEc;
        if (p == mine || p.filename().native().rfind(prefix, 0) != 0 ||
            fs::symlink_status(p, stEc).type() != fs::file_type::regular) continue;
        taken.push_back(p);
    }
    std::sort(taken.begin(), taken.end());
    if (!mine.empty()) taken.push_back(mine);
    for (const fs::path& p : taken) {
        if (!detail::readMediaRescueNotices(p, out)) continue;   // kept for next time
        std::error_code rmEc;
        fs::remove(p, rmEc);
    }
    return out;
}

struct MediaRescueResult {
    bool        written = false;
    std::string path;    ///< the copy, when written
    std::string error;   ///< both attempts, when not
};

/// Write `bytes` — the guest's whole disk — as the rescue copy of
/// `imagePath` (see the file comment). `ext` replaces the image's extension
/// in the copy's name ("" keeps it); `suffix` follows it. `why` is the reason
/// the last save failed, for the log line. Never touches `imagePath`.
inline MediaRescueResult rescueMediumBytes(const std::string& imagePath,
                                           const std::vector<uint8_t>& bytes,
                                           const std::string& ext,
                                           const std::string& suffix,
                                           const char* tag, const std::string& why)
{
    namespace fs = std::filesystem;
    MediaRescueResult r;
    const fs::path image = pom2::fsPath(imagePath);
    std::string stem = pom2::utf8(image.stem());
    if (stem.empty()) stem = "unsaved-disk";
    const std::string copyExt = ext.empty() ? pom2::utf8(image.extension()) : ext;

    std::vector<std::pair<fs::path, bool>> dirs;
    const fs::path beside = image.has_parent_path() ? image.parent_path() : fs::path(".");
    if (!imagePath.empty() && (!mediaFolderIsOffVolume(beside) || mediaImageIsThere(image)))
        dirs.emplace_back(beside, false);
    const std::string fallback = mediaRescueFallbackDir();
    if (!fallback.empty()) dirs.emplace_back(pom2::fsPath(fallback), true);

    const std::string what = imagePath.empty() ? std::string("a disk") : imagePath;
    const std::string base = detail::rescueBaseName(stem);
    for (const auto& [dir, create] : dirs) {
        std::error_code ec;
        if (create) fs::create_directories(dir, ec);
        std::string failure;
        for (int n = 1; n <= detail::kRescueNameLimit; ++n) {
            const auto target = detail::rescueCandidate(dir, base, copyExt, suffix, n);
            if (fs::exists(fs::symlink_status(target, ec))) continue;
            if (!pom2::writeFileAtomic(target, bytes.data(), bytes.size(), ec, /*replaceExisting=*/false)) {
                // A concurrent rescue can publish after the probe. Windows
                // can report a collision with a different error mapping.
                std::error_code probe;
                if (ec == std::errc::file_exists || fs::exists(fs::symlink_status(target, probe))) continue;
                failure = pom2::utf8(target) + ": " + ec.message();
                break;
            }
            markPersistentStateDirty();
            r.written = true;
            r.path = pom2::utf8(target);
            log().error(tag, what + " could not be saved" + (why.empty() ? std::string() : " (" + why + ")") +
                        ". The guest's disk was kept as " + r.path + "; the image itself was not touched.");
            if (!recordMediaRescueNotice({r.path, imagePath}) && !mediaRescueNoticeFile().empty())
                log().error(tag, "The notice for the next launch could not be written to " +
                            mediaRescueNoticeFile());
            return r;
        }
        if (!r.error.empty()) r.error += "; ";
        r.error += failure.empty() ? pom2::utf8(dir) + ": no unused rescue filename" : failure;
    }
    if (dirs.empty()) r.error = "no folder to write a copy into";
    log().error(tag, what + " could not be saved" + (why.empty() ? std::string() : " (" + why + ")") +
                ", and no rescue copy could be written either (" + r.error +
                "). The guest's writes to this disk are lost.");
    return r;
}

}  // namespace pom2

#endif // POM2_MEDIA_RESCUE_H
