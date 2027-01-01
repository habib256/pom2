// POM2 — GPL-3.0-or-later
#pragma once
#include <array>
#include <optional>
#include <string>

namespace pom2 {
struct SessionFileSelection {
    bool save;
    std::string path;
    /// Save: record each drive's source file path (SessionMedia.h).
    bool recordPaths = true;
    /// Open: put the recorded source files back in their drives.
    bool reopenDisks = false;
    /// Open: the session's breakpoints and watches replace the running
    /// debugger's even when it holds some (else: only an empty one's).
    bool replaceDebugger = false;
    /// Save: the user confirmed replacing an existing entry.
    bool replaceExisting = false;
};
// UI thread only, without the machine lock. File operations belong to the
// caller, which reports success/failure through complete().
class SessionFilePicker {
public:
    void open(bool save);
    std::optional<SessionFileSelection> render();
    void complete(bool ok, const std::string& error, bool nameTaken = false);
    /// The three ticks (disk paths, reopen the disks, session breakpoints
    /// replace mine), as File > Session options items — the native file
    /// dialog has no room for them — and in this window.
    void renderMenuOptions();
    /// The privacy tick, for every save a person makes (quick slots too).
    bool recordPaths() const { return recordPaths_; }
private:
    void renderTick();
    bool recordPaths_ = true, reopenDisks_ = false, replaceDebugger_ = false;
    bool setPath(const std::string& path);
    std::optional<SessionFileSelection> submit(bool replace = false);
    std::array<char, 4096> path_{};
    std::string error_;
    bool save_ = false, opening_ = false, closing_ = false, replacing_ = false;
};
}
