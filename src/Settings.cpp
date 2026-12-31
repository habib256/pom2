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

#include "Settings.h"
#include "AtomicFileReplace.h"
#include "Logger.h"
#include "MediaFileLock.h"
#include "PersistentFs.h"
#include "ReadWholeFile.h"
#include "ResourcePaths.h"
#include "Utf8Path.h"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <memory>
#include <sstream>

namespace pom2 {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kMaxSettingsBytes = 4u * 1024u * 1024u;

// Resolve the per-user POM2 state file.
//
// The directory itself is `pom2::userConfigDir()` — shared with the ImGui
// layout file so ONE function decides where POM2's configuration lives.
// This used to be a private copy of the platform dance, and main.cpp held a
// third one for `imgui.ini` with a comment saying it "mirrors
// Settings::resolveStorePath"; a mirror is a thing that can stop matching,
// and under Emscripten it had — neither copy knew about the IDBFS mount, so
// both wrote to MEMFS and the browser build lost every setting on reload.
//
// The fallbacks stay here rather than in ResourcePaths because they are
// this store's: an empty config dir means "put the file somewhere the user
// can still find it", and for a settings store that is a dotfile in $HOME.
fs::path resolveStorePath()
{
    if (const fs::path dir = pom2::userConfigDir(); !dir.empty())
        return dir / "state.cfg";
    if (const fs::path home = pom2::envPath("HOME"); !home.empty())
        return home / ".pom2_state";
    // No writable home either — the working directory is the last resort.
    return fs::path("pom2_state.cfg");
}

std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

// Escape the record-separator and the escape char so arbitrary string values
// round-trip through the line-oriented `key=value` store: a newline would
// otherwise split one entry into two (the second dropped as a no-`=` line),
// and a backslash is escaped to keep the encoding unambiguous.
//
// A KEY needs two more escapes a value does not, because load() decides where
// a record starts and where it splits BEFORE it unescapes anything:
//   '='  — the split is on the FIRST '=', so a key containing one lands half
//          of itself in the value ("a=b" → key "a", value "b=v") and the
//          setting silently becomes a different setting.
//   '#'  — only at position 0, where it makes the whole line a comment and
//          the key vanishes on the next load.
// Values are exempt from both: a '#' after column 0 is data, and every '='
// past the first is data too. `isKey` therefore widens the escape set rather
// than changing it for everyone — state.cfg stays readable for the ~200 keys
// that need neither.
std::string escapeValue(const std::string& s, bool isKey = false)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (isKey && c == '=') { out += "\\="; continue; }
        if (isKey && c == '#' && i == 0) { out += "\\#"; continue; }
        // Leading/trailing space & tab must be escaped too: load() runs the
        // value through trim() (needed to drop a CRLF '\r' artifact), which
        // would otherwise silently strip boundary whitespace from a value —
        // e.g. a path legitimately ending in a space. Escaping only the
        // boundary chars keeps interior spaces readable in the file.
        const bool boundary = (i == 0 || i + 1 == s.size());
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case ' ':  out += boundary ? "\\s" : " ";  break;
            case '\t': out += boundary ? "\\t" : "\t"; break;
            default:   out += c;      break;
        }
    }
    return out;
}

std::string unescapeValue(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char n = s[++i];
            if      (n == 'n')  out += '\n';
            else if (n == 'r')  out += '\r';
            else if (n == 's')  out += ' ';
            else if (n == 't')  out += '\t';
            else if (n == '=')  out += '=';    // key-only escapes (see above)
            else if (n == '#')  out += '#';
            else if (n == '\\') out += '\\';
            else { out += '\\'; out += n; }   // unknown escape — pass through
        } else {
            out += s[i];
        }
    }
    return out;
}

// `C:\new\test` typed into state.cfg by hand — the file's header invites
// edits — decoded `\n` and `\t` and came back as "C:" + newline + "ew" + tab
// (bug hunt 2026-11-17). POM2's writer doubles every backslash, so a value
// it wrote normally starts with two backslashes after a drive letter. When
// an escaped control character produces a single backslash after the colon,
// save() also escapes the colon to keep those values distinct.
bool handTypedWindowsPath(const std::string& v)
{
    return v.size() >= 4 && std::isalpha(static_cast<unsigned char>(v[0])) &&
           v[1] == ':' && v[2] == '\\' && v[3] != '\\';
}

// True when every backslash in `v` starts one of the escapes escapeValue
// writes (`\\ \n \r \s \t \= \#`). A hand-typed UNC path `\\nas\new\disk.dsk`
// has a `\d`, which POM2's writer never emits, so the value was typed and is
// kept verbatim; unescaped, it came back as `\nas` + newline + `ew…` (bug
// hunt 2026-12-22). A hand-typed `disks\test.dsk` is still ambiguous: every
// backslash there starts a valid escape, so it reads as `disks` + tab + `est`.
bool onlyWrittenEscapes(const std::string& v)
{
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] != '\\') continue;
        if (i + 1 == v.size()) return false;
        const char n = v[++i];
        if (n != '\\' && n != 'n' && n != 'r' && n != 's' && n != 't' && n != '=' && n != '#')
            return false;
    }
    return true;
}

std::string decodeValue(std::string raw)
{
    if (handTypedWindowsPath(raw)) return raw;
    if (raw.size() >= 5 && raw[1] == '\\' && raw[2] == ':' && raw[3] == '\\' &&
        std::isalpha(static_cast<unsigned char>(raw[0])) &&
        (raw[4] == 'n' || raw[4] == 'r' || raw[4] == 's' || raw[4] == 't'))
        raw.erase(1, 1);
    if (!onlyWrittenEscapes(raw)) return raw;
    return unescapeValue(raw);
}

// Index of the '=' that separates key from value: the first one NOT preceded
// by an odd run of backslashes. A plain `find('=')` would split inside the
// `\=` an escaped key writes, turning "a\=b=v" into key "a\" / value "b=v".
size_t findSeparator(const std::string& line)
{
    size_t backslashes = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\\') { ++backslashes; continue; }
        if (line[i] == '=' && (backslashes % 2) == 0) return i;
        backslashes = 0;
    }
    return std::string::npos;
}

void parseStore(const std::string& text, std::map<std::string, std::string>& out)
{
    std::istringstream input(text);
    std::string line;
    bool first = true;
    while (std::getline(input, line)) {
        // A UTF-8 BOM is what a Windows text editor leaves behind when a user
        // hand-edits state.cfg (the header invites exactly that). Those three
        // bytes glue themselves to the first key, which then matches nothing
        // and is silently dropped — one setting lost, no message, and only on
        // the machine where someone opened the file in Notepad.
        if (first) {
            first = false;
            if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF)
                line.erase(0, 3);
        }
        line = trim(line);
        // A '#' is a comment marker ONLY at the start of a line — stripping
        // after the first '#' anywhere would truncate any value that legally
        // contains '#' (e.g. a disk path "/home/u/My#Disks/game.dsk").
        if (line.empty() || line[0] == '#') continue;

        const size_t eq = findSeparator(line);
        if (eq == std::string::npos) continue;
        const std::string key   = unescapeValue(trim(line.substr(0, eq)));
        if (!key.empty()) out[key] = decodeValue(trim(line.substr(eq + 1)));
    }
}

} // namespace

bool Settings::load()
{
    store.clear();
    heldPaths_.clear();
    lastWritten_.clear();
    hasWritten_ = false;
    knowsFile_ = false;
    unreadableOnDisk_ = false;
    const fs::path path = resolveStorePath();
    // A file that is there but could not be read is NOT a first run: the
    // session starts on defaults, and the first save would rename those
    // defaults over every setting the user had (the AI token with them).
    // save() moves it aside instead — see setAsideUnreadable().
    auto refuse = [&](const std::string& why) {
        pom2::log().warn("Settings", why + pom2::utf8(path) +
                         " — it will be kept aside, not overwritten");
        unreadableOnDisk_ = true;
        return false;
    };
    {
        std::error_code ec;
        const auto type = fs::status(path, ec).type();
        if (type == fs::file_type::not_found &&
            (!ec || ec == std::errc::no_such_file_or_directory)) {
            knowsFile_ = true;   // no file: every key set from here on is ours
            return false;
        }
        if (ec || type != fs::file_type::regular)
            return refuse("Cannot read settings file (not a regular file): ");
    }
    // ONE handle, read to its end (ReadWholeFile.h). A size taken first and a
    // second open after it raced a second POM2's save: the rename between the
    // two left a good file "unreadable" (a size that no longer matched), and
    // this process's next save set it aside.
    std::string text;
    switch (readWholeFile(path, text, kMaxSettingsBytes)) {
        case FileRead::Ok:         break;
        case FileRead::CannotOpen: return refuse("Cannot open settings file: ");
        case FileRead::Failed:     return refuse("Cannot read complete settings file: ");
        case FileRead::TooLarge:   return refuse("Refusing oversized settings file: ");
    }
    parseStore(text, store);
    lastWritten_ = store;
    knowsFile_ = true;
    pom2::log().info("Settings",
        "Loaded " + std::to_string(store.size()) + " keys from " + pom2::utf8(path));
    return true;
}

bool Settings::setAsideUnreadable(const fs::path& path) const
{
    fs::path base = path;
    base += ".unreadable-" + std::to_string(static_cast<long long>(std::time(nullptr)));
    for (unsigned suffix = 0; ; ++suffix) {
        fs::path aside = base;
        if (suffix != 0) aside += "-" + std::to_string(suffix);
        std::error_code ec;
        if (moveFileToNewPath(path, aside, ec)) {
            pom2::log().warn("Settings", "Kept the unreadable settings file as " +
                             pom2::utf8(aside));
            break;
        }
        std::error_code probe;
        const auto source = fs::symlink_status(path, probe);
        if (source.type() == fs::file_type::not_found &&
            (!probe || probe == std::errc::no_such_file_or_directory)) break;
        if (ec == std::errc::file_exists || fs::exists(fs::symlink_status(aside, probe))) continue;
        pom2::log().warn("Settings", "Not saving: cannot move the unreadable " +
                         pom2::utf8(path) + " aside (" + ec.message() + ")");
        return false;
    }
    unreadableOnDisk_ = false;
    return true;
}

bool Settings::save() const
{
    // Central read-only gate. Kiosk must never write state.cfg, and the
    // call sites scattered across the UI cannot each be trusted to
    // remember that — before this, only 4 of them checked, so a
    // `--kiosk` session that toggled to the GUI (F10) and changed a
    // profile or a slot silently rewrote the user's config. Reported as
    // success: callers treat `false` as an I/O error worth warning about,
    // and suppression is not an error.
    if (readOnly_) return true;
    // Nothing changed since this process last wrote the file: skip. The check
    // is against what we wrote, not against the file.
    if (hasWritten_ && store == lastWritten_) return true;
    const fs::path path = copyPath_.empty() ? resolveStorePath() : copyPath_;
    // Validate the encoded size before moving aside an unreadable file or
    // preparing a replacement. Escape sequences count toward the same limit
    // the reader applies to the file on disk.
    const auto tooLarge = [&] {
        pom2::log().warn("Settings", "Cannot save " + pom2::utf8(path) +
                         ": encoded settings exceed 4 MiB");
        return false;
    };
    // Another POM2 window, or an editor, may have written the file since this
    // process last read or wrote it. Until 2026-12-31 a save put this
    // process's whole store over it, so the last window closed undid every
    // setting changed in the others. Now the file is read again, one save at
    // a time (MediaFileLock.h), and only the keys changed HERE go over it.
    // The other window's values are not taken into the running store: this
    // machine is not the one they describe. (Idea: Casso @ 913dcf14, MIT.)
    // Known limit: a key absent when this process loaded and set since counts
    // as changed here, a default written at the first quit included.
    std::map<std::string, std::string> merged;
    const std::map<std::string, std::string>* out = &store;
    std::unique_ptr<MediaCommitLock> turn;
    if (copyPath_.empty()) turn = std::make_unique<MediaCommitLock>(pom2::utf8(path));
    std::error_code readEc;
    if (copyPath_.empty() && knowsFile_ && fs::is_regular_file(path, readEc)) {
        std::string onDisk;
        if (readWholeFile(path, onDisk, kMaxSettingsBytes) == FileRead::Ok) {
            parseStore(onDisk, merged);
            for (const auto& [key, value] : store) {
                const auto was = lastWritten_.find(key);
                if (was == lastWritten_.end() || was->second != value) merged[key] = value;
            }
            for (const auto& entry : lastWritten_)
                if (store.count(entry.first) == 0) merged.erase(entry.first);
            out = &merged;
        }
    }
    std::string text = "# POM2 runtime config — written automatically on exit.\n"
                       "# Edit by hand at your own risk; unknown keys are preserved.\n";
    for (const auto& [key, value] : *out) {
        const auto remaining = kMaxSettingsBytes - text.size();
        if (key.size() > remaining || value.size() > remaining - key.size()) return tooLarge();
        const auto escapedKey = escapeValue(key, /*isKey=*/true);
        auto escapedValue = escapeValue(value);
        if (handTypedWindowsPath(escapedValue)) escapedValue.insert(1, 1, '\\');
        if (escapedKey.size() + escapedValue.size() + 2 > remaining) return tooLarge();
        text += escapedKey;
        text += '=';
        text += escapedValue;
        text += '\n';
    }
    if (unreadableOnDisk_ && !setAsideUnreadable(path)) return false;
    // Unique per process AND per call: two POM2 instances sharing one $HOME
    // both used to open `state.cfg.tmp` with trunc and interleave their
    // writes. See tempSiblingPath().
    const fs::path tmp  = pom2::tempSiblingPath(path);
    // Every early return below must take the temp file with it: a leftover
    // `state.cfg.<pid>-<n>.pom2tmp` beside the config is debris the user
    // cannot interpret, and a full disk (the commonest reason to get here)
    // would grow one on every save attempt.
    auto discardTemp = [&tmp] {
        std::error_code rm;
        fs::remove(tmp, rm);
    };
    std::error_code tmpEc;
    if (!pom2::prepareTempPath(tmp, tmpEc)) {
        pom2::log().warn("Settings",
            "Cannot prepare " + pom2::utf8(tmp) + ": " + tmpEc.message());
        return false;
    }
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            pom2::log().warn("Settings",
                "Cannot open " + pom2::utf8(tmp) + " for write");
            discardTemp();
            return false;
        }
        f.write(text.data(), static_cast<std::streamsize>(text.size()));
        // Flush + close BEFORE the rename so a deferred write error (disk full /
        // quota) is observed here — checking the stream while it's still open
        // misses the failure and would rename a truncated .tmp over the good
        // config, defeating the whole atomic-write dance.
        f.flush();
        f.close();
        if (!f) {
            pom2::log().warn("Settings", "Write/flush failed on " + pom2::utf8(tmp));
            discardTemp();
            return false;
        }
    }
    // state.cfg holds the AI control server's auth token, which is the whole
    // of that server's security: anyone who can read it can drive the
    // emulator, mount images and write snapshots over the user's files. A
    // 0644 file in a shared $HOME hands it to every local account. Set the
    // mode on the TEMP file, before the rename, so the published file is
    // never briefly world-readable. Windows ignores POSIX bits — the API is a
    // no-op there and the file inherits the directory ACL, which for
    // %APPDATA%\POM2 is already per-user.
    {
        std::error_code permEc;
        fs::permissions(tmp,
                        fs::perms::owner_read | fs::perms::owner_write,
                        fs::perm_options::replace, permEc);
        // Best effort: a filesystem with no permission model (FAT, MEMFS)
        // fails here and that is not a reason to lose the user's settings.
    }
    std::error_code ec;
    if (!replaceFileAtomic(tmp, path, ec)) {
        pom2::log().warn("Settings",
            "Rename " + pom2::utf8(tmp) + " → " + pom2::utf8(path) + " failed: " + ec.message());
        discardTemp();
        return false;
    }
    // Native: the rename above is already durable. Browser: the file now
    // exists in the IDBFS mount's memory image and nowhere else until the
    // frame loop's pump flushes it to IndexedDB. No-op off Emscripten.
    markPersistentStateDirty();
    lastWritten_ = store;
    hasWritten_  = true;
    knowsFile_   = true;
    return true;
}

std::string Settings::getString(const std::string& key, const std::string& def) const
{
    auto it = store.find(key);
    return it == store.end() ? def : it->second;
}

bool Settings::getBool(const std::string& key, bool def) const
{
    auto it = store.find(key);
    if (it == store.end()) return def;
    const std::string& v = it->second;
    if (v == "true" || v == "1" || v == "yes" || v == "on")  return true;
    if (v == "false" || v == "0" || v == "no" || v == "off") return false;
    return def;
}

// True when `idx` (where std::sto* stopped) is the end of the value, give or
// take trailing blanks — a hand-edited "42 " is still an honest 42, while
// "42 rpm" is not.
static bool fullyConsumed(const std::string& s, size_t idx)
{
    while (idx < s.size() && (s[idx] == ' ' || s[idx] == '\t')) ++idx;
    return idx == s.size();
}

// Both numeric getters reject a PARTIAL parse: `std::stoi("6503 # comment")`
// happily returns 6503 and `std::stof("1.5x")` returns 1.5f, so a hand-edited
// state.cfg line with a trailing comment or a stray unit silently yielded a
// value the user never wrote — and "4M" became a 4-cycle CPU budget rather
// than falling back to the default. The whole value (bar surrounding
// whitespace, which load() already trims) must be consumed, the same rule
// parseIntPositive (CliDispatcher.cpp) applies to command-line numbers.
int Settings::getInt(const std::string& key, int def) const
{
    auto it = store.find(key);
    if (it == store.end()) return def;
    try {
        size_t idx = 0;
        const int v = std::stoi(it->second, &idx);
        return fullyConsumed(it->second, idx) ? v : def;
    } catch (...) { return def; }
}

float Settings::getFloat(const std::string& key, float def) const
{
    auto it = store.find(key);
    if (it == store.end()) return def;
    try {
        size_t idx = 0;
        const float v = std::stof(it->second, &idx);
        // `nan` and `inf` parse, and pass every downstream `<`/`>` clamp and
        // `std::clamp`: `master_volume = nan` silenced the mixer and was
        // saved back on quit (bug hunt 2026-09-17).
        return fullyConsumed(it->second, idx) && std::isfinite(v) ? v : def;
    } catch (...) { return def; }
}

void Settings::setString(const std::string& key, std::string value)
{
    if (value.empty()) {
        if (heldPaths_.count(key)) return;   // see holdUnresolvedPath()
    } else {
        heldPaths_.erase(key);
    }
    store[key] = std::move(value);
}
void Settings::setBool  (const std::string& key, bool  v) { store[key] = v ? "true" : "false"; }
void Settings::setInt   (const std::string& key, int   v) { store[key] = std::to_string(v); }
void Settings::setFloat (const std::string& key, float v)
{
    // A bare `os << v` uses ostream's DEFAULT precision of 6 significant
    // digits, which is not enough to round-trip a float: 1.0f/3.0f writes as
    // "0.333333" and reads back as a different float. Every float setting —
    // all five volumes, ui_scale, and the ~15 NTSC/CRT + voxel shader
    // parameters — therefore shifted slightly on the first save/load cycle,
    // so what the user dialled in was not what they got back. (The drift is
    // one-shot, not cumulative: the reloaded value re-serialises to the same
    // text.) `max_digits10` (9 for float) is the guaranteed round-trip width.
    //
    // Emit the SHORTEST width that still round-trips rather than always 9, so
    // state.cfg keeps values like "0.5" instead of "0.500000000" — the file
    // header invites hand-editing, and a wall of noise digits works against
    // that. Everyday values cost one extra conversion; only the genuinely
    // awkward ones widen.
    std::string out;
    for (int prec = 6; prec <= std::numeric_limits<float>::max_digits10; ++prec) {
        std::ostringstream os;
        os << std::setprecision(prec) << v;
        out = os.str();
        float back = 0.0f;
        try { back = std::stof(out); } catch (...) { continue; }
        if (back == v) break;
    }
    store[key] = out;
}

std::string Settings::getStorePath() const { return pom2::utf8(resolveStorePath()); }

bool Settings::saveCopyTo(const fs::path& path) const
{
    if (path.empty()) return false;
    Settings copy;
    copy.store = store;
    copy.copyPath_ = path;
    return copy.save();
}

std::filesystem::path settingsSidePath(const std::string& storePath,
                                       const std::string& name)
{
    const fs::path store(pom2::fsPath(storePath));
    const fs::path dir = store.has_parent_path() ? store.parent_path() : fs::path(".");
    const std::string base = pom2::utf8(store.filename());
    if (!base.empty() && base[0] == '.') return dir / pom2::fsPath(".pom2_" + name);
    return dir / pom2::fsPath(name);
}

std::vector<std::string> readPathListFile(const fs::path& file, bool* failed)
{
    std::vector<std::string> out;
    std::string text;
    const FileRead read = readWholeFile(file, text);
    std::error_code ec;
    if (failed)
        *failed = read != FileRead::Ok &&
                  fs::symlink_status(file, ec).type() != fs::file_type::not_found;
    std::istringstream f(text);
    std::string line;
    while (std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (!line.empty()) out.push_back(line);
    }
    return out;
}

bool writePathListFile(const fs::path& file, const std::vector<std::string>& paths,
                       std::error_code& ec)
{
    std::string text;
    for (const auto& p : paths)
        if (!p.empty() && p.find('\n') == std::string::npos) text += p + '\n';
    return writeFileAtomic(file, text.data(), text.size(), ec);
}

} // namespace pom2
