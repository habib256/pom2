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
// a quick load first saves the machine as it stands under a unique name in
// `<user data>/quicksaves/`. The window adopts that checkpoint after a
// successful load. Undo makes a checkpoint the same way, for redo. A refused
// load that left the machine alone keeps the previous checkpoint; a refused
// quick load that tore the machine down first (a failed rebuild) keeps the
// NEW checkpoint as the undo, the only copy of the machine the user had, and
// a refused Undo of that kind keeps its own file and names the other one.
// If the machine cannot be saved, the
// load still happens and the status reports that undo is unavailable.
#pragma once
#include <filesystem>
#include <mutex>
#include <string>

class EmulationController;

namespace pom2 {

class QuickSlots {
public:
    QuickSlots() = default;
    ~QuickSlots();
    QuickSlots(const QuickSlots&) = delete;
    QuickSlots& operator=(const QuickSlots&) = delete;

    enum class Action { Save, Load, SaveNew, UndoLoad };
    struct Result {
        bool ok = false;
        std::string message;   ///< for the status line
    };

    /// Slot N's file (1-9), where it lives now.
    std::filesystem::path slotPath(int slot) const;
    const std::filesystem::path& undoPath() const { return undoPath_; }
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
    void discardUndo();
    std::filesystem::path defaultDir_;
    std::filesystem::path undoPath_;
    /// Cleanup of an obsolete checkpoint failed. Keep its path for a
    /// later cleanup attempt. run() is UI-thread only.
    bool undoStale_ = false;
};

}
