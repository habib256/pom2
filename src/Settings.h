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

// Settings — minimal "remember runtime config across sessions" facility.
//
// Stored at userConfigDir()/state.cfg: platform configuration directory on
// desktop, /persistent (IDBFS) in the browser. With no usable configuration
// directory, fall back to $HOME/.pom2_state, then ./pom2_state.cfg if HOME is
// absent. The layout normally shares that directory, but has its own
// .pom2_imgui.ini / imgui.ini fallback. Plain key=value lines, one per setting.
// Unknown keys are preserved on round-trip, so a binary that drops a setting
// doesn't lose user data.
//
// Loading is lossy-safe: a missing file, malformed line, or unparseable
// value all fall back to the caller's default. The host (MainWindow) must
// sanity-check each path it reads (e.g. mount only if the file still exists).
//
// Saving is atomic: a sibling temporary, `state.cfg.<pid>-<n>.pom2tmp`, is
// renamed over the live file, so a crash mid-write leaves the old config
// whole. Its name is unique per process and per call
// (`tempSiblingPath`): two POM2 instances sharing one fixed name would publish
// a file made of both. Two windows share the file: a save reads it again and
// writes only the keys changed in this process.

#ifndef POM2_SETTINGS_H
#define POM2_SETTINGS_H

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace pom2 {

class Settings
{
public:
    /// Load `state.cfg` from the well-known location. Missing or
    /// malformed file → empty store (defaults will apply at the call
    /// site). Returns true if a file was successfully read; false on a
    /// missing file (not an error condition), and false too on a file that
    /// is there but unreadable, not a regular file or over 4 MiB — that one
    /// is set aside by the next save(), never overwritten.
    bool load();

    /// Persist the current key/value store. Atomic rename. Returns true
    /// on success; logs a warning on failure (no exceptions).
    /// The encoded output must fit the reader's 4 MiB limit.
    ///
    /// Only what changed here since the last load() or save() goes over the
    /// file: a key another POM2 window, or an editor, changed meanwhile keeps
    /// its value there, and does not enter this store. A Settings that never
    /// called load() writes its whole store.
    ///
    /// A save whose content matches the last one this process wrote is
    /// skipped. The browser build relies on it: its MainWindow is never
    /// destroyed, so it persists on a heartbeat, and each beat must not cost a
    /// file write and an IndexedDB round-trip.
    bool save() const;
    /// Write a snapshot through the same encoding and atomic file writer.
    bool saveCopyTo(const std::filesystem::path& path) const;

    /// Suppress ALL writes (kiosk). Set once when the session is or
    /// becomes settings-read-only; `save()` then returns true without
    /// touching the file. Central because the call sites are spread over
    /// the whole UI and cannot each be relied on to check.
    void setReadOnly(bool ro) { readOnly_ = ro; }
    bool readOnly() const     { return readOnly_; }

    /// Get a value or fall back to the default. Conversion failures
    /// also fall back. Booleans accept "true"/"false", "1"/"0", "yes"/"no"
    /// and "on"/"off".
    std::string getString(const std::string& key, const std::string& def = "") const;
    bool        getBool  (const std::string& key, bool        def = false) const;
    int         getInt   (const std::string& key, int         def = 0)     const;
    float       getFloat (const std::string& key, float       def = 0.0f)  const;

    void setString(const std::string& key, std::string value);
    void setBool  (const std::string& key, bool   value);
    void setInt   (const std::string& key, int    value);
    void setFloat (const std::string& key, float  value);
    /// Absent and empty are different (a missing `slot_N_card` means the
    /// default map), so an undo has to know which one it is restoring.
    bool has  (const std::string& key) const { return store.count(key) != 0; }
    /// Every key that starts with `prefix`, in order.
    std::vector<std::string> keysWithPrefix(const std::string& prefix) const
    {
        std::vector<std::string> out;
        for (auto it = store.lower_bound(prefix); it != store.end() && it->first.compare(0, prefix.size(), prefix) == 0; ++it)
            out.push_back(it->first);
        return out;
    }

    /// Hold a media path key whose file could not be found at launch (an
    /// external drive not plugged in yet, a share not mounted). The bay comes
    /// up empty, and every quit-time writer records an empty bay as "": while
    /// the key is held, setString(key, "") keeps the configured path; any
    /// non-empty value releases the hold.
    void holdUnresolvedPath(const std::string& key) { heldPaths_.insert(key); }
    void erase(const std::string& key)
    {
        store.erase(key);
        heldPaths_.erase(key);
    }

    /// One key's previous state, so a refused change can be undone EXACTLY.
    /// Never undo with `getString(key, "")`: writing "" over an ABSENT key
    /// states the opposite. A missing `slot_N_card` means "use the default
    /// card map", an empty one "no card in that slot" — a refused Apply undone
    /// that way on a fresh install leaves the next launch with no card at all.
    struct Saved {
        bool        present = false;
        std::string value;
        bool        held = false;
    };
    Saved capture(const std::string& key) const
    {
        return Saved{has(key), getString(key, ""), heldPaths_.count(key) != 0};
    }
    void restore(const std::string& key, const Saved& saved)
    {
        erase(key);
        if (saved.present) store[key] = saved.value;
        if (saved.held) heldPaths_.insert(key);
    }

    /// True when `load()` found no file, or an empty one: the "is this a first
    /// run?" test. The browser build uses it to choose between a returning
    /// visitor's panel layout and the chrome-light default.
    bool empty() const { return store.empty(); }

    /// Resolved file path (visible in About / log).
    std::string getStorePath() const;

private:
    std::filesystem::path copyPath_;
    std::map<std::string, std::string> store;
    bool readOnly_ = false;   // see setReadOnly()
    std::set<std::string> heldPaths_;   // see holdUnresolvedPath()
    /// Snapshot of `store` as of the last load or successful write, what
    /// save() compares with to find the keys changed here; whether there has
    /// been a write, and whether the snapshot stands for the file at all.
    /// Mutable because save() is const — it does not change what the store
    /// holds, only what is known about the file.
    mutable std::map<std::string, std::string> lastWritten_;
    mutable bool hasWritten_ = false;
    mutable bool knowsFile_ = false;
    /// load() found a file it could not read (permissions, I/O error,
    /// oversized, not a regular file). The first save renames it to
    /// a free `state.cfg.unreadable-<time>[-<suffix>]` name instead of
    /// replacing it, and refuses to write if that move fails.
    mutable bool unreadableOnDisk_ = false;
    bool setAsideUnreadable(const std::filesystem::path& path) const;
};

// ─── Side files: a list of paths beside state.cfg, one per line ──────────
// (the kiosk's extra ROM folders live in one, since kiosk keeps state.cfg
// read-only).

/// `name` in the directory that holds `storePath`. When the store is the
/// bare `$HOME/.pom2_state` fallback, the side file is a dotfile too
/// (`.pom2_<name>`) rather than a stray file in the home folder.
std::filesystem::path settingsSidePath(const std::string& storePath,
                                       const std::string& name);

/// Every non-empty line, whether or not the path exists NOW: a folder on a
/// USB stick or a share that is not mounted yet is still the user's choice.
/// A reader skips missing entries; only an explicit removal drops one.
/// `failed`, when given, is set when the file is there but could not be read
/// to its end: the answer is then empty and must not be saved over the file.
std::vector<std::string> readPathListFile(const std::filesystem::path& file,
                                          bool* failed = nullptr);

/// Atomic replace (temp + rename): a crash or a full disk leaves the old list.
/// CR, LF and NUL cannot round-trip in a path. Reject the entire update.
bool writePathListFile(const std::filesystem::path& file,
                       const std::vector<std::string>& paths,
                       std::error_code& ec);

} // namespace pom2

#endif // POM2_SETTINGS_H
