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
// read-only folder or file, a sector image whose file was deleted or renamed
// away — refused by policy, DiskImage_WriteBack.cpp —, a hard-disk image
// that is gone, on Windows a file another program holds without delete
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
//      read-only, the volume is full, it is gone),
//   2. `<fallback>/<name>.guest-<timestamp><ext>`, where the host names the
//      fallback (`setMediaRescueFallbackDir`): the desktop and pom2_headless
//      `<user data>/unsaved-media`, the libretro core its save folder's
//      `pom2/unsaved-media`. An SDK host names none unless it wants one.
//
// Never over an existing file (`writeFileAtomic(…, replaceExisting=false)`,
// an exclusive publish), and never into the image itself, which a rescue
// does not touch. Both attempts failing is logged with both reasons.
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
// worker is joined, or by a host thread that owns the machine outright. The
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
#include "Utf8Path.h"

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace pom2 {

namespace detail {
struct MediaRescueConfig {
    std::mutex  m;
    std::string fallbackDir;   ///< UTF-8; empty: beside the image only
    std::string noticeFile;    ///< UTF-8; empty: the log is the only notice
    static MediaRescueConfig& instance() {
        // Leaked: a card can be destroyed while statics are torn down.
        static MediaRescueConfig* c = new MediaRescueConfig;
        return *c;
    }
};

/// `<dir>/<stem>.guest-YYYYMMDD-HHMMSS<ext><suffix>`, never an existing
/// file (MediaAutosave.h's `divertedSiblingFor`, with the extension chosen by
/// the caller: a hard disk's copy is the bare volume, a sector image whose
/// tracks no longer decode is a `.recovered.woz`).
inline std::filesystem::path rescueNameIn(const std::filesystem::path& dir,
                                          const std::string& stem,
                                          const std::string& ext,
                                          const std::string& suffix)
{
    namespace fs = std::filesystem;
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
    const std::string base = stem + ".guest-" + stamp;
    for (int n = 1; n < 1000; ++n) {
        const fs::path candidate = dir /
            pom2::fsPath(base + (n > 1 ? "-" + std::to_string(n) : std::string()) + ext + suffix);
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(candidate, ec))) return candidate;
    }
    return dir / pom2::fsPath(base + "-x" + ext + suffix);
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
    if (file.empty()) return false;
    const std::filesystem::path p = pom2::fsPath(file);
    std::error_code ec;
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::app);
    if (!out) return false;
    out << entry.rescue << '\t' << entry.image << '\n';
    out.close();
    return static_cast<bool>(out);
}

/// Read the notice file's entries and delete it: what the next launch shows,
/// once. Empty when there is none.
inline std::vector<MediaRescueEntry> takeMediaRescueNotices(const std::string& file)
{
    std::vector<MediaRescueEntry> out;
    if (file.empty()) return out;
    const std::filesystem::path p = pom2::fsPath(file);
    {
        std::ifstream in(p, std::ios::binary);
        if (!in) return out;
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            const auto tab = line.find('\t');
            MediaRescueEntry e;
            e.rescue = line.substr(0, tab);
            if (tab != std::string::npos) e.image = line.substr(tab + 1);
            out.push_back(std::move(e));
        }
    }
    std::error_code ec;
    std::filesystem::remove(p, ec);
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

    std::vector<fs::path> dirs;
    if (!imagePath.empty()) dirs.push_back(image.has_parent_path() ? image.parent_path() : fs::path("."));
    const std::string fallback = mediaRescueFallbackDir();
    if (!fallback.empty()) dirs.push_back(pom2::fsPath(fallback));

    const std::string what = imagePath.empty() ? std::string("a disk") : imagePath;
    for (std::size_t i = 0; i < dirs.size(); ++i) {
        std::error_code ec;
        if (i > 0) fs::create_directories(dirs[i], ec);   // the fallback, made on demand
        const fs::path target = detail::rescueNameIn(dirs[i], stem, copyExt, suffix);
        ec.clear();
        if (pom2::writeFileAtomic(target, bytes.data(), bytes.size(), ec, /*replaceExisting=*/false)) {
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
        r.error += pom2::utf8(target) + ": " + (ec ? ec.message() : std::string("write failed"));
    }
    if (dirs.empty()) r.error = "no folder to write a copy into";
    log().error(tag, what + " could not be saved" + (why.empty() ? std::string() : " (" + why + ")") +
                ", and no rescue copy could be written either (" + r.error +
                "). The guest's writes to this disk are lost.");
    return r;
}

}  // namespace pom2

#endif // POM2_MEDIA_RESCUE_H
