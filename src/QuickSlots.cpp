// POM2 — GPL-3.0-or-later
// QuickSlots — see the header.
#include "QuickSlots.h"
#include "MachineRestartEpoch.h"

#include "AtomicFileReplace.h"
#include "ResourcePaths.h"
#include "SessionFiles.h"
#include "Utf8Path.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>
#include <system_error>
#include <utility>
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

QuickSlots::~QuickSlots()
{
    discardUndo();
}

void QuickSlots::discardUndo()
{
    if (undoPath_.empty()) return;
    std::error_code ec;
    std::filesystem::remove(undoPath_, ec);
    undoStale_ = bool(ec);
    if (!undoStale_) undoPath_.clear();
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
            const auto session = pom2::fsPath(anchor());
            const auto folder = session.empty() ? defaultDirectory() : session.parent_path();
            const auto stem = session.empty() ? std::string("state") : pom2::utf8(session.stem());
            const std::tm tm = localNow(std::time(nullptr));
            char stamp[32];
            std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
            target = folder / pom2::fsPath(stem + "-" + stamp + ".pom2session");
        }
        std::filesystem::create_directories(target.parent_path(), ec);
        std::string error;
        std::filesystem::path written;
        const bool ok = action == Action::SaveNew
            ? saveNewSessionFile(ctrl, target, written, error, save)
            : saveSessionFile(ctrl, pom2::utf8(target), error, save);
        if (!ok) {
            result.message = (action == Action::Save ? "Quick save " + name : std::string("State"))
                           + " not saved: " + error;
            return result;
        }
        if (action == Action::SaveNew) target = std::move(written);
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
        if (undoStale_) discardUndo();
        source = undoPath_;
        if (undoStale_ || source.empty() || !std::filesystem::is_regular_file(source, ec)) {
            result.message = "No load to undo";
            return result;
        }
    }
    const auto folder = defaultDirectory();
    std::filesystem::create_directories(folder, ec);
    // Keep the previous checkpoint until the load succeeds. Each window
    // saves a separate archive even when the numbered slots are shared.
    auto preferred = tempSiblingPath(folder / "undo-last-load");
    preferred.replace_extension(".pom2session");
    std::filesystem::path checkpoint;
    std::string undoError;
    const bool haveUndo = saveNewSessionFile(ctrl, preferred, checkpoint, undoError, save);
    std::vector<std::string> notes;
    SessionLoadOptions load;
    load.debugger = DebuggerRestore::Auto;   // never takes a developer's stops away
    load.notes    = &notes;
    std::string error;
    const uint64_t restartsBefore = machineRestartEpoch().load(std::memory_order_relaxed);
    if (!loadSessionFile(ctrl, source.u8string(), error, load)) {
        // A refusal that left the machine alone drops the checkpoint. One
        // that tore the machine down first (a rebuild whose install failed:
        // it cold-boots and says so) leaves that checkpoint the ONLY copy of
        // the machine the user had — deleting it lost it (bug hunt
        // 2026-12-09). The cold boot and the time jump bump the epoch.
        const bool replaced =
            machineRestartEpoch().load(std::memory_order_relaxed) != restartsBefore;
        if (haveUndo && replaced && action == Action::Load) {
            discardUndo();
            undoPath_ = std::move(checkpoint);
            undoStale_ = false;
            result.message = "Slot " + std::to_string(slot) + " not loaded: " + error +
                             " - Ctrl+Alt+0 restores the machine you had";
        } else if (haveUndo && replaced) {
            // An Undo whose install failed: its own file (the machine the
            // user asked to go back to) is fine and stays the undo, so a
            // second Ctrl+Alt+0 retries it; the machine it replaced is kept
            // beside it, named (round 3 of the same hunt: it was deleted).
            result.message = "Undo not loaded: " + error + " - Ctrl+Alt+0 tries again; the machine "
                             "you had is saved as " + pom2::utf8(checkpoint);
        } else {
            if (haveUndo) std::filesystem::remove(checkpoint, ec);
            result.message = (action == Action::Load ? "Slot " + std::to_string(slot) : std::string("Undo"))
                           + " not loaded: " + error;
        }
        return result;
    }
    discardUndo();
    if (haveUndo) {
        undoPath_ = std::move(checkpoint);
        undoStale_ = false;
    }
    result.ok = true;
    if (action == Action::Load)
        result.message = "Loaded " + name + " (saved " + clockText(writtenAt(source)) + ")" +
                         (haveUndo ? " - Ctrl+Alt+0 undoes it" : " - no undo: " + undoError);
    else
        result.message = std::string("Undid the last load") +
                         (haveUndo ? " - Ctrl+Alt+0 again redoes it" : " - no redo: " + undoError);
    result.message += joined(notes);
    return result;
}

}
