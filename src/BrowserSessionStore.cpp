// POM2 — GPL-3.0-or-later
#include "BrowserSessionStore.h"
#include "AtomicFileReplace.h"
#include "EmulationController.h"
#include "PersistentFs.h"
#include "SessionFiles.h"
#include "Utf8Path.h"
#include <filesystem>
#include <fstream>
#include <utility>

namespace pom2 {
BrowserSessionStore::BrowserSessionStore(std::string directory)
{
    sessionPaths_[0] = pom2::utf8(pom2::fsPath(directory) / "browser-resume.pom2session");
    sessionPaths_[1] = pom2::utf8(pom2::fsPath(directory) / "browser-resume-next.pom2session");
    markerPath_ = pom2::utf8(pom2::fsPath(directory) / "browser-resume.enabled");
}
bool BrowserSessionStore::readMarker(bool& running)
{
    initialized_ = true;
    std::error_code ec;
    if (!std::filesystem::exists(pom2::fsPath(markerPath_), ec) && !ec) return false;
    enabled_ = true;
    std::ifstream marker(pom2::fsPath(markerPath_), std::ios::binary);
    std::array<char, 16> data{};
    marker.read(data.data(), data.size());
    const std::string text(data.data(), size_t(marker.gcount()));
    if (marker.bad() || (text != "running\n0\n" && text != "running\n1\n" &&
                        text != "stopped\n0\n" && text != "stopped\n1\n")) {
        error_ = "Invalid browser resume marker.";
        suspended_ = true;
        return false;
    }
    active_ = text[text.size() - 2] - '0';
    running = text[0] == 'r';
    return true;
}

bool BrowserSessionStore::publishMarker(int generation, bool running)
{
    const std::string text = std::string(running ? "running\n" : "stopped\n") +
                             char('0' + generation) + '\n';
    std::error_code ec;
    if (writeFileAtomic(pom2::fsPath(markerPath_), text.data(), text.size(), ec)) return true;
    error_ = "Cannot store browser resume marker: " + ec.message();
    suspended_ = true;
    return false;
}

void BrowserSessionStore::initializeWithoutRestore()
{
    if (initialized_) return;
    bool running = false;
    if (!readMarker(running)) return;
    suspended_ = true;
    error_ = "this visit was opened from a link or embedded, so it is not saved; "
             "your saved machine is kept for the next normal visit";
}

void BrowserSessionStore::initialize(EmulationController& ctrl)
{
    if (initialized_) return;
    bool running = false;
    if (!readMarker(running)) return;
    SessionRunState saved = SessionRunState::NotRecorded;
    SessionLoadOptions load;
    load.runState = &saved;
    if (!loadSessionFile(ctrl, sessionPaths_[active_], error_, load)) {
        // The marked generation is unreadable (damaged, or refused after a
        // firmware or format change): fall back to the other one, which is
        // the previous good checkpoint. Protect it before writing again.
        const int other = active_ == 0 ? 1 : 0;
        std::string olderError;
        std::error_code oec;
        if (std::filesystem::exists(pom2::fsPath(sessionPaths_[other]), oec) &&
            loadSessionFile(ctrl, sessionPaths_[other], olderError, load)) {
            active_ = other;
            // The marker described the failed archive. The older archive
            // supplies its own mode, defaulting to stopped if absent.
            running = saved == SessionRunState::Running;
            error_.clear();
            if (publishMarker(active_, running)) markPersistentStateDirty();
            else repairMarkerRunning_ = running;
        } else {
            active_ = other;
            suspended_ = true;
            return;
        }
    }
    ctrl.setMode(running ? EmulationController::Mode::Running : EmulationController::Mode::Stopped);
}
bool BrowserSessionStore::setEnabled(EmulationController& ctrl, bool enabled)
{
    // A click that beats the startup restore (main.cpp waits out the boot
    // countdown first) used to mark the store initialised WITHOUT reading the
    // marker: the stored machine was never restored, and with active_ still
    // -1 the next checkpoint overwrote the COMMITTED generation, breaking the
    // write-the-inactive-file-first rule. Read it first.
    if (!initialized_) initialize(ctrl);
    if (!enabled) {
        std::error_code ec;
        std::filesystem::remove(pom2::fsPath(markerPath_), ec);
        if (ec) { error_ = "Cannot disable browser resume: " + ec.message(); return false; }
        // Both generations go too: without the marker nothing reads them
        // again, and each is up to 32 MiB of IndexedDB quota holding the
        // user's disk images. Best effort — the marker is what disables.
        for (const auto& path : sessionPaths_) std::filesystem::remove(pom2::fsPath(path), ec);
        enabled_ = false; suspended_ = false; error_.clear(); active_ = -1;
        repairMarkerRunning_.reset();
        markPersistentStateDirty();
        return true;
    }
    enabled_ = true; suspended_ = false; error_.clear();
    checkpoint(ctrl, ctrl.getMode() == EmulationController::Mode::Running);
    return !suspended_;
}
void BrowserSessionStore::checkpoint(EmulationController& ctrl, bool running)
{
    if (!initialized_ || !enabled_ || suspended_) return;
    if (!pom2::persistentStoreAvailable()) return;   // would never land
    if (repairMarkerRunning_) {
        // The disk marker still names the failed slot. Writing a checkpoint
        // there before this repair would publish it under the old marker.
        if (!publishMarker(active_, *repairMarkerRunning_)) return;
        repairMarkerRunning_.reset();
        markPersistentStateDirty();
    }
    // Write the inactive generation, then atomically publish its mode and
    // index. A failed marker write cannot replace the last committed session.
    const int next = active_ == 0 ? 1 : 0;
    // Collect a floppy/block autosave the executor has already finished. The
    // browser's executor completes inline, but the medium stays "write-back
    // pending" until the next poll, and the capture refuses a pending medium:
    // a heartbeat or pagehide landing in that one-frame window suspended
    // automatic resume for good. Twice: a poll may start a capture as well.
    ctrl.pollMediaWriteBacks();
    ctrl.pollMediaWriteBacks();
    // The debugger's breakpoints and watches ride along (SessionDebugger.h);
    // no host path — this machine's MEMFS paths name nothing worth reopening.
    SessionSaveOptions save;
    save.debugger = true;
    save.stopped = !running;    // hiding the tab can have temporarily parked it
    // A refusal at capture time is the machine's, of this moment (a printer
    // byte not yet taken, a medium owing its write, a rebuild — or a card no
    // session holds): no file was touched, the committed generation stands,
    // and the next heartbeat tries again. Only a failed WRITE suspends — the
    // archive or the marker — because retrying it every ten seconds would
    // only repeat the failure. Any failure used to suspend for the whole
    // visit, Retry in a menu the only way out (bug hunt 2026-12-19).
    bool refused = false;
    if (!saveSessionFile(ctrl, sessionPaths_[next], error_, save, nullptr, &refused)) {
        if (!refused) suspended_ = true;
        return;
    }
    error_.clear();
    if (publishMarker(next, running)) active_ = next;
    markPersistentStateDirty();
}
}
