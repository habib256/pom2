// POM2 — GPL-3.0-or-later
// QuickSlots — see the header.
#include "QuickSlots.h"

#include "ResourcePaths.h"
#include "SessionFiles.h"
#include "Utf8Path.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>
#include <system_error>
#include <vector>

namespace pom2 {
namespace {

std::mutex& anchorMutex() { static std::mutex m; return m; }
std::string& anchorPath() { static std::string p; return p; }

std::tm localNow(std::time_t t)
{
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    return tm;
}

std::string clockText(std::time_t t)
{
    const std::tm tm = localNow(t);
    char text[16];
    std::strftime(text, sizeof text, "%H:%M:%S", &tm);
    return text;
}

std::string sizeText(const std::filesystem::path& file)
{
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(file, ec);
    if (ec) return "?";
    char text[32];
    if (bytes >= 1024 * 1024) std::snprintf(text, sizeof text, "%.1f MB", double(bytes) / (1024.0 * 1024.0));
    else                      std::snprintf(text, sizeof text, "%.0f KB", double(bytes) / 1024.0);
    return text;
}

// When a file was written, as a wall-clock time (C++17 has no clock_cast).
std::time_t writtenAt(const std::filesystem::path& file)
{
    std::error_code ec;
    const auto when = std::filesystem::last_write_time(file, ec);
    if (ec) return std::time(nullptr);
    const auto now = std::filesystem::file_time_type::clock::now();
    const auto wall = std::chrono::system_clock::now() +
        std::chrono::duration_cast<std::chrono::system_clock::duration>(when - now);
    return std::chrono::system_clock::to_time_t(wall);
}

std::string joined(const std::vector<std::string>& notes)
{
    std::string out;
    for (const auto& n : notes) out += "\n" + n;
    return out;
}

}  // namespace

void QuickSlots::anchorOn(const std::string& sessionPath)
{
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(std::filesystem::u8path(sessionPath), ec);
    std::lock_guard<std::mutex> lock(anchorMutex());
    anchorPath() = ec ? sessionPath : absolute.lexically_normal().u8string();
}

std::string QuickSlots::anchor()
{
    std::lock_guard<std::mutex> lock(anchorMutex());
    return anchorPath();
}

std::filesystem::path QuickSlots::defaultDirectory() const
{
    return defaultDir_.empty() ? userDataDir() / "quicksaves" : defaultDir_;
}

std::filesystem::path QuickSlots::directory() const
{
    const std::string a = anchor();
    return a.empty() ? defaultDirectory() : std::filesystem::u8path(a).parent_path();
}

std::filesystem::path QuickSlots::slotPath(int slot) const
{
    const std::string a = anchor();
    const std::string n = std::to_string(slot);
    if (a.empty()) return defaultDirectory() / pom2::fsPath("slot" + n + ".pom2session");
    const auto session = std::filesystem::u8path(a);
    return session.parent_path() / pom2::fsPath(session.stem().u8string() + "-slot" + n + ".pom2session");
}

std::filesystem::path QuickSlots::undoPath() const
{
    return defaultDirectory() / "undo-last-load.pom2session";
}

QuickSlots::Result QuickSlots::run(EmulationController& ctrl, Action action, int slot, bool recordPaths)
{
    Result result;
    SessionSaveOptions save;
    save.recordPaths = recordPaths;
    save.debugger    = true;
    std::error_code ec;
    const std::string name = "slot " + std::to_string(slot);

    if (action == Action::Save || action == Action::SaveNew) {
        std::filesystem::path target;
        if (action == Action::Save) {
            if (slot < 1 || slot > 9) { result.message = "No quick-save slot " + std::to_string(slot); return result; }
            target = slotPath(slot);
        } else {
            // A new file each time, named by the time: never overwrites.
            const std::string a = anchor();
            const std::string stem = a.empty() ? std::string("state")
                                               : std::filesystem::u8path(a).stem().u8string();
            const std::tm tm = localNow(std::time(nullptr));
            char stamp[32];
            std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
            target = directory() / pom2::fsPath(stem + "-" + stamp + ".pom2session");
            for (int n = 2; std::filesystem::exists(target, ec) && n < 100; ++n)
                target = directory() / pom2::fsPath(stem + "-" + stamp + "-" + std::to_string(n) + ".pom2session");
        }
        std::filesystem::create_directories(target.parent_path(), ec);
        std::string error;
        if (!saveSessionFile(ctrl, target.u8string(), error, save)) {
            result.message = (action == Action::Save ? "Quick save " + name : std::string("State"))
                           + " not saved: " + error;
            return result;
        }
        result.ok = true;
        result.message = (action == Action::Save ? "Saved " + name : std::string("Saved the state")) +
                         " at " + clockText(std::time(nullptr)) + " (" + sizeText(target) + "): " +
                         target.u8string();
        return result;
    }

    // A load: the machine as it stands is saved aside first (below).
    std::filesystem::path source;
    if (action == Action::Load) {
        if (slot < 1 || slot > 9) { result.message = "No quick-save slot " + std::to_string(slot); return result; }
        source = slotPath(slot);
        if (!std::filesystem::is_regular_file(source, ec)) {
            result.message = "Slot " + std::to_string(slot) + " is empty (" + source.u8string() + ")";
            return result;
        }
    } else {
        source = undoPath();
        if (undoStale_) {
            // The file on disk is the undo of an EARLIER load (it could not be
            // replaced or removed, below): loading it would undo something
            // else. Another try at removing it, then nothing to undo.
            std::filesystem::remove(source, ec);
            undoStale_ = std::filesystem::exists(source, ec);
            result.message = "No load to undo";
            return result;
        }
        if (!std::filesystem::is_regular_file(source, ec)) {
            result.message = "No load to undo";
            return result;
        }
    }
    std::filesystem::create_directories(undoPath().parent_path(), ec);
    // The machine as it stands goes to a SIBLING first, never straight over
    // the undo file: a load that is then refused (a session this build
    // cannot take) used to have destroyed the undo of the previous load,
    // for nothing. The sibling becomes the undo file only once the load has
    // happened — and for an undo, a second undo then redoes.
    const auto aside = undoPath().parent_path() /
        (action == Action::UndoLoad ? "undo-last-load.next.pom2session"
                                    : "undo-last-load.pending.pom2session");
    std::string undoError;
    const bool haveUndo = saveSessionFile(ctrl, aside.u8string(), undoError, save);
    std::vector<std::string> notes;
    SessionLoadOptions load;
    load.debugger = DebuggerRestore::Auto;   // never takes a developer's stops away
    load.notes    = &notes;
    std::string error;
    if (!loadSessionFile(ctrl, source.u8string(), error, load)) {
        std::filesystem::remove(aside, ec);  // the undo file is as it was
        result.message = (action == Action::Load ? "Slot " + std::to_string(slot) : std::string("Undo"))
                       + " not loaded: " + error;
        return result;
    }
    bool undoKept = false;
    if (haveUndo) {
        std::filesystem::rename(aside, undoPath(), ec);
        if (ec) {   // a host whose rename will not replace: make room, once
            std::error_code removed;
            std::filesystem::remove(undoPath(), removed);
            ec.clear();
            std::filesystem::rename(aside, undoPath(), ec);
        }
        undoKept = !ec;
        if (!undoKept) undoError = "the undo file could not be written: " + ec.message();
    }
    if (!undoKept) {
        // No undo of THIS load: the old file would undo something else (the
        // load before, or for an undo the very state just loaded), so it goes.
        std::filesystem::remove(aside, ec);
        std::filesystem::remove(undoPath(), ec);
    }
    // A file that would not go (Windows: another process holds it open) is
    // still there and still wrong: remembered as such, so Ctrl+Alt+0 says
    // there is nothing to undo instead of loading it.
    std::error_code gone;
    undoStale_ = !undoKept && std::filesystem::exists(undoPath(), gone);
    result.ok = true;
    if (action == Action::Load)
        result.message = "Loaded " + name + " (saved " + clockText(writtenAt(source)) + ")" +
                         (undoKept ? " - Ctrl+Alt+0 undoes it" : " - no undo: " + undoError);
    else
        result.message = std::string("Undid the last load") +
                         (undoKept ? " - Ctrl+Alt+0 again redoes it" : "");
    result.message += joined(notes);
    return result;
}

}
