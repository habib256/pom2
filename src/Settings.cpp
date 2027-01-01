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

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <sstream>
#include <string_view>

namespace pom2 {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kMaxSettingsBytes = 4u * 1024u * 1024u;

// The directory is `pom2::userConfigDir()`, shared with the ImGui layout file:
// ONE function decides where the configuration lives (a private copy that
// misses the browser's IDBFS mount writes to MEMFS and loses every setting on
// reload). Only the fallbacks are this store's own: with no config dir, a
// dotfile in $HOME, where the user can still find it.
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

// Escape so any string round-trips through the line-oriented `key=value` store.
// A KEY needs two more escapes, because load() finds where a record starts and
// splits BEFORE it unescapes: '=' (the split is on the first one) and a '#' at
// position 0 (the whole line would be a comment). In a value both are data, so
// values are not escaped for them and state.cfg stays readable.
std::string escapeValue(const std::string& s, bool isKey = false)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (isKey && c == '=') { out += "\\="; continue; }
        if (isKey && c == '#' && i == 0) { out += "\\#"; continue; }
        // Boundary space & tab are escaped: load() trims the value (to drop a
        // CRLF '\r'), which would strip a path that ends in a space. Interior
        // ones stay readable.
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

// `C:\new\test` typed into state.cfg by hand must not decode its `\n` and
// `\t`. POM2's writer doubles every backslash, so a value it wrote normally
// has two after a drive letter. When an escaped control character produces a
// single backslash after the colon, save() also escapes the colon to keep
// those values distinct.
bool handTypedWindowsPath(const std::string& v)
{
    return v.size() >= 4 && std::isalpha(static_cast<unsigned char>(v[0])) &&
           v[1] == ':' && v[2] == '\\' && v[3] != '\\';
}

// True when every backslash in `v` starts one of the escapes escapeValue
// writes (`\\ \n \r \s \t \= \#`). A hand-typed UNC path `\\nas\new\disk.dsk`
// has a `\d`, which POM2's writer never emits, so the value was typed and is
// kept verbatim. Known limit: in a hand-typed `disks\test.dsk` every backslash
// starts a valid escape, so it reads as `disks` + tab + `est`.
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
        // A Windows editor may leave a UTF-8 BOM: glued to the first key, it
        // would silently lose that setting.
        if (first) {
            first = false;
            if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF)
                line.erase(0, 3);
        }
        line = trim(line);
        // '#' marks a comment ONLY at the start of a line: a value may hold
        // one (a path "/home/u/My#Disks/game.dsk").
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
    // ONE handle, read to its end (ReadWholeFile.h): a size taken first and a
    // second open would race another POM2's save (a rename between the two),
    // and a good file would look unreadable and be set aside.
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
    // Central read-only gate (kiosk, also after F10 to the GUI); see
    // Settings.h (setReadOnly). Reported as success: callers treat `false` as
    // an I/O error worth warning about, and suppression is not one.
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
    // process last read or wrote it: it is read again, one save at a time
    // (MediaFileLock.h), and only the keys changed HERE go over it. The other
    // window's values are not taken into the running store: this machine is
    // not the one they describe. (Idea: Casso @ 913dcf14, MIT.)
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
    // Unique per process AND per call, so two POM2 instances sharing one $HOME
    // never write the same temp file. See tempSiblingPath().
    const fs::path tmp  = pom2::tempSiblingPath(path);
    // Every early return below must take the temp file with it: a full disk
    // would otherwise leave one more beside the config on every save attempt.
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
        // Flush + close BEFORE the check: a deferred write error (disk full,
        // quota) does not show on an open stream, and a truncated temp file
        // would be renamed over the good config.
        f.flush();
        f.close();
        if (!f) {
            pom2::log().warn("Settings", "Write/flush failed on " + pom2::utf8(tmp));
            discardTemp();
            return false;
        }
    }
    // state.cfg holds the AI control server's auth token: whoever reads it can
    // drive the emulator, mount images and write snapshots over the user's
    // files, and a 0644 file in a shared $HOME hands it to every local account.
    // Owner-only, set on the TEMP file, before the rename, so the published
    // file is never briefly world-readable. A no-op on Windows, where
    // %APPDATA%\POM2 already has a per-user ACL.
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

// Both numeric getters reject a PARTIAL parse: std::stoi reads a hand-edited
// "4M" as 4, a 4-cycle CPU budget. The whole value must be consumed, or the
// default applies; parseIntPositive (CliDispatcher.cpp) has the same rule.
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

// Use the same decimal point in both directions. Parse through double so
// that a representable subnormal float does not trigger strtof's ERANGE.
static bool parseSettingFloat(const std::string& text, float& value)
{
    std::istringstream input(text);
    input.imbue(std::locale::classic());
    double number;
    if (!(input >> number) || !std::isfinite(number)) return false;
    if (!input.eof()) {
        const auto end = input.tellg();
        if (end < 0 || !fullyConsumed(text, static_cast<size_t>(end))) return false;
    }
    // The shortest spelling of FLT_MAX may be just above its exact value.
    const double limit = std::numeric_limits<float>::max();
    const double halfStep = (limit - std::nextafter(std::numeric_limits<float>::max(), 0.0f)) / 2;
    if (std::abs(number) >= limit + halfStep) return false;
    value = static_cast<float>(std::clamp(number, -limit, limit));
    if (value != 0) return true;
    // Do not turn a nonzero mantissa that underflowed into a valid zero.
    const auto mantissa = std::string_view(text).substr(0, text.find_first_of("eE"));
    return mantissa.find_first_of("123456789") == std::string_view::npos;
}

float Settings::getFloat(const std::string& key, float def) const
{
    const auto it = store.find(key);
    float value;
    return it != store.end() && parseSettingFloat(it->second, value) ? value : def;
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
    // ostream's default 6 digits do not round-trip a float (1.0f/3.0f writes
    // "0.333333" and comes back different: a one-shot shift, not cumulative);
    // `max_digits10` (9) always does. Emit the SHORTEST width that round-trips,
    // so the hand-editable file keeps "0.5", not "0.500000000".
    std::string out;
    for (int prec = 6; prec <= std::numeric_limits<float>::max_digits10; ++prec) {
        std::ostringstream os;
        os.imbue(std::locale::classic());
        os << std::setprecision(prec) << v;
        out = os.str();
        float back = 0.0f;
        if (parseSettingFloat(out, back) && back == v) break;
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
    if (read != FileRead::Ok) return {};
    if (text.find('\0') != std::string::npos) {
        if (failed) *failed = true;
        return {};
    }
    size_t pos = text.compare(0, 3, "\xef\xbb\xbf") == 0 ? 3 : 0;
    while (pos < text.size()) {
        const auto end = text.find_first_of("\r\n", pos);
        if (end != pos) out.push_back(text.substr(pos, end - pos));
        if (end == std::string::npos) break;
        pos = end + 1;
    }
    return out;
}

bool writePathListFile(const fs::path& file, const std::vector<std::string>& paths,
                       std::error_code& ec)
{
    std::string text;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        if (p.find_first_of("\r\n\0", 0, 3) != std::string::npos) {
            ec = std::make_error_code(std::errc::invalid_argument);
            return false;
        }
        // Escape a literal leading BOM by writing the file's own BOM.
        if (text.empty() && p.compare(0, 3, "\xef\xbb\xbf") == 0) text += "\xef\xbb\xbf";
        text += p + '\n';
    }
    return writeFileAtomic(file, text.data(), text.size(), ec);
}

} // namespace pom2
