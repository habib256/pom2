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

// Minimal levelled logger — thread-safe stderr sink with a tag per message.
// Used everywhere a subsystem wants to log something:
//   pom2::log().info("ROM", "Loaded apple2.rom");

#ifndef POM2_LOGGER_H
#define POM2_LOGGER_H

#include <cstddef>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>

namespace pom2 {

enum class LogLevel { Debug = 0, Info = 1, Warn = 2, Error = 3 };

/// The longest message a single log line may carry, before the tail is
/// dropped. No POM2 message comes near it; a value read out of `state.cfg`
/// or a name read off a filesystem has no bound at all, and a megabyte of it
/// scrolling past is a log the user cannot read.
inline constexpr std::size_t kLogMaxMessageBytes = 8192;

/// Make an ARBITRARY string safe to hand to a terminal.
///
/// Every log message here is built by concatenation, and what is concatenated
/// in is routinely NOT ours: a disk path out of `state.cfg`, a filename off
/// the host filesystem, a path out of a `tnfs://` URL. On POSIX a filename is
/// any byte but '/' and NUL, so all of these are legal names:
///
///   "\x1b[2J\x1b[31mPWNED.dsk"                    — clears the screen, recolours it
///   "\x1b]0;owned\x07b.dsk"                       — rewrites the window title
///   "a.dsk\n[ERROR] ROM: apple2e.rom checksum FAILED"  — forges a whole log line
///
/// The third is the one that costs: it produces a message the user will
/// report as POM2's, about a subsystem that never spoke. So printable ASCII
/// and any byte >= 0x80 (UTF-8 — the messages are full of it) pass through,
/// and every C0 control plus DEL becomes a visible escape. One line in, one
/// line out.
inline std::string sanitizeLogText(const std::string& in)
{
    std::string out;
    out.reserve(in.size());
    const std::size_t n = in.size() < kLogMaxMessageBytes
                        ? in.size() : kLogMaxMessageBytes;
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        if (c >= 0x20 && c != 0x7F) { out += static_cast<char>(c); continue; }
        switch (c) {
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: {
                static const char hex[] = "0123456789ABCDEF";
                out += "\\x";
                out += hex[(c >> 4) & 0xF];
                out += hex[c & 0xF];
                break;
            }
        }
    }
    if (in.size() > n) out += "\\...(truncated)";
    return out;
}

class Logger
{
public:
    void log(LogLevel level, const char* tag, const std::string& msg) {
        static const char* names[] = { "DEBUG", "INFO", "WARN", "ERROR" };
        // Sanitised OUTSIDE the lock: it is pure string work, and the mutex
        // exists only to keep two threads' fprintf from interleaving.
        const std::string safeTag = sanitizeLogText(tag ? tag : "");
        const std::string safeMsg = sanitizeLogText(msg);
        std::lock_guard<std::mutex> lk(mtx);
        if (sink_) {
            // A host's own log (a libretro frontend) has its own level
            // filter: it gets every line.
            sink_(sinkUser_, level, safeTag.c_str(), safeMsg.c_str());
            return;
        }
        // The console: what a user needs to see by default — the version,
        // the machine, the media, and anything wrong. The plumbing (which
        // card ROM was found where, audio buffer sizes, start-up resets) is
        // Debug, shown with POM2_LOG=debug.
        if (static_cast<int>(level) < minLevel_) return;
        if (level == LogLevel::Info && minLevel_ > static_cast<int>(LogLevel::Debug) &&
            repeatedJustNow(safeTag, safeMsg))
            return;
        std::fprintf(stderr, "[%s] %s: %s\n",
                     names[static_cast<int>(level)], safeTag.c_str(),
                     safeMsg.c_str());
    }
    /// Send every line to `sink` instead of stderr (a host with its own log,
    /// such as a libretro frontend); null restores stderr. The sink runs
    /// under the logger's lock and must not log itself.
    using Sink = void (*)(void* user, LogLevel level, const char* tag, const char* message);
    void setSink(Sink sink, void* user) {
        std::lock_guard<std::mutex> lk(mtx);
        sink_ = sink;
        sinkUser_ = user;
    }
    /// The lowest level the console prints (never applied to a sink).
    /// Default Info; $POM2_LOG = debug | info | warn | error overrides it.
    void setConsoleLevel(LogLevel level) {
        std::lock_guard<std::mutex> lk(mtx);
        minLevel_ = static_cast<int>(level);
    }
    Logger() {
        if (const char* e = std::getenv("POM2_LOG")) {
            const std::string v(e);
            if (v == "debug") minLevel_ = 0;
            else if (v == "warn") minLevel_ = 2;
            else if (v == "error") minLevel_ = 3;
        }
    }

    void debug(const char* tag, const std::string& m) { log(LogLevel::Debug, tag, m); }
    void info (const char* tag, const std::string& m) { log(LogLevel::Info,  tag, m); }
    void warn (const char* tag, const std::string& m) { log(LogLevel::Warn,  tag, m); }
    void error(const char* tag, const std::string& m) { log(LogLevel::Error, tag, m); }
private:
    /// The same Info line again within a second: start-up builds the default
    /// machine and then the saved profile, so "Loaded DIRTBIKE.dsk" came
    /// three times. One second, so an event that really repeats (a save, a
    /// mount) is still reported each time it happens. Called under `mtx`.
    bool repeatedJustNow(const std::string& tag, const std::string& msg) {
        const auto now = std::chrono::steady_clock::now();
        const std::size_t h = std::hash<std::string>{}(tag + '\x1f' + msg);
        for (Recent& r : recent_)
            if (r.hash == h && now - r.at < std::chrono::seconds(1)) { r.at = now; return true; }
        recent_[recentNext_] = {h, now};
        recentNext_ = (recentNext_ + 1) % (sizeof recent_ / sizeof recent_[0]);
        return false;
    }
    struct Recent { std::size_t hash = 0; std::chrono::steady_clock::time_point at{}; };
    Recent recent_[16];
    std::size_t recentNext_ = 0;
    int minLevel_ = static_cast<int>(LogLevel::Info);
    std::mutex mtx;
    Sink sink_ = nullptr;
    void* sinkUser_ = nullptr;
};

/// IMMORTAL on purpose: `*new Logger` is never destroyed, so `log()` stays
/// usable for the whole life of the process — including after main() returns.
/// A plain function-local static is registered with atexit and destroyed in
/// reverse construction order, and the logger is reached from every thread
/// POM2 owns: a detached reaper, a guarded worker on its way out through the
/// exception barrier, or a static destructor in another translation unit all
/// log AFTER that point, and each would then lock a destroyed std::mutex —
/// undefined behaviour, at exit, where nobody can diagnose it. Leaking one
/// mutex and a FILE* the OS reclaims anyway is the cheaper half of the trade.
inline Logger& log() { static Logger& g = *new Logger(); return g; }

} // namespace pom2

#endif // POM2_LOGGER_H
