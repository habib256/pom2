// POM2 — GPL-3.0-or-later
// QuickSlots — save and load the machine in one key, as every emulator user
// expects: Ctrl+Alt+Shift+1…9 saves slot N, Ctrl+Alt+1…9 loads it,
// Ctrl+Alt+Shift+0 saves to a new file named by the time, Ctrl+Alt+0 undoes
// the last load (the chord policy: KeyChord.h quickSlotChord). Also in the
// File menu, the command palette (`session.quicksave.N`, …) and the
// Debugger's "Save state here".
//
// A slot is an ordinary .pom2session, written through saveSessionFile —
// atomic, off `stateMutex`, the same refusals with the same messages — and
// carrying the debugger's working state (SessionDebugger.h).
//
// ── Where the slots live ────────────────────────────────────────────────
// Next to the session a person last LOADED by name in this run (command
// line, File ▸ Open session, HTTP): `part4.pom2session` gives
// `part4-slot1.pom2session` … beside it, so each project keeps its own
// slots and they are plain files the user sees. Before any such load, in
// `<user data>/quicksaves/` (`slot1.pom2session` …). A quick load does not
// move the anchor. The status line names the file every time.
//
// ── Undo ────────────────────────────────────────────────────────────────
// A session load drops the rewind ring (the timeline it leaves is gone), so
// a quick load first saves the machine as it stands to
// `<user data>/quicksaves/undo-last-load.pom2session`; "undo last load"
// loads that — saving the current state there first, so a second undo
// redoes. If the machine cannot be saved (an unsupported card), the load
// still happens and the status says there is no undo.
#pragma once
#include <filesystem>
#include <mutex>
#include <string>

class EmulationController;

namespace pom2 {

class QuickSlots {
public:
    enum class Action { Save, Load, SaveNew, UndoLoad };
    struct Result {
        bool ok = false;
        std::string message;   ///< for the status line
    };

    /// Slot N's file (1-9), where it lives now.
    std::filesystem::path slotPath(int slot) const;
    std::filesystem::path undoPath() const;
    /// The directory the slots live in now (created on the first save).
    std::filesystem::path directory() const;

    /// `recordPaths`: the File menu's privacy tick (one option for every
    /// save). UI thread, no lock held.
    Result run(EmulationController& controller, Action action, int slot, bool recordPaths);

    /// The session a person loaded by name: the slots go next to it.
    /// Thread-safe (the CLI and the AI server load from their threads).
    static void anchorOn(const std::string& sessionPath);
    static std::string anchor();
    /// Tests: the directory used before any anchor (default: user data).
    void setDefaultDirectory(std::filesystem::path dir) { defaultDir_ = std::move(dir); }

private:
    std::filesystem::path defaultDirectory() const;
    std::filesystem::path defaultDir_;
};

}
