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

// UserLayouts — "Previous layout" and the personal layouts of View ▸ Layout.
//
// ── Why this exists ──────────────────────────────────────────────────────
// A layout preset REBUILDS the dock tree and opens and closes panels. Until
// 2026-11-29 that was a one-way door: a user who had arranged the dock by
// hand on a small laptop screen tried French Touch Dev and lost his own
// arrangement, with nothing to bring it back (Grouik's report). So:
//
//   * before a preset or a saved layout is applied, the arrangement on screen
//     is kept (`UndoSlot`), and "Previous layout" puts it back — itself
//     undoable, so the user flips between two arrangements;
//   * "Save current layout as…" names the arrangement and keeps it, under the
//     presets in the same menu, in the palette, across launches (`Store`).
//
// ── What a layout is (`Snapshot`) ────────────────────────────────────────
// Everything a preset changes, so that putting one back undoes ALL of it:
// ImGui's own settings text (`SaveIniSettingsToMemory`: the dock tree, each
// window's place and size, the selected tabs), which catalogued panels are
// open, the Monitor II frame (Mini-Apple II turns it on, the others off) and
// the main window's size (Mini-Apple II sets it). A panel is named by its catalog
// COMMAND id (`panel.debugger`), which PanelCatalog.h promises never changes
// once shipped — the enum order may.
//
// ── Where ────────────────────────────────────────────────────────────────
// One file per layout, `<slug>.pom2layout`, in `userConfigDir()/layouts/`
// (the caller passes the directory; this file does no platform lookup). Not
// state.cfg: an ImGui settings text is several KB of multi-line data, and
// the store is a flat key=value file read whole at every launch. A file each
// also makes a layout something a user can copy to another machine. Under
// Emscripten userConfigDir() is the IDBFS mount, so the browser keeps them.
// The kept "previous" arrangement is `_previous.pom2layout` beside them: a
// slug never starts with '_', so it cannot collide with a personal layout
// and `list()` never shows it.
//
// ── Why it is ImGui- and GL-free ─────────────────────────────────────────
// Same reason as MouseGrab.h / KeyChord.h / CardShortcutMenu.h: naming,
// file names, ordering, the file format and the undo swap are decisions, and
// decisions inside an ImGui callback are ones no test reaches. The ImGui half
// (capture, the between-frames load, the menu) is MainWindow_Layouts.cpp.
// Pinned by `user_layouts`.

#ifndef POM2_USER_LAYOUTS_H
#define POM2_USER_LAYOUTS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pom2::layouts {

inline constexpr const char* kExtension     = ".pom2layout";
/// File stem of the kept "previous" arrangement (see the header comment).
inline constexpr const char* kUndoStem      = "_previous";
/// Palette id prefix of a personal layout: `layout.user.<slug>`.
inline constexpr const char* kCommandPrefix = "layout.user.";
/// A display name is at most this many BYTES of UTF-8 (cut on a code-point
/// boundary). A menu row, not a sentence.
inline constexpr std::size_t kMaxNameBytes  = 64;
/// A slug is at most this long before a "-2" de-duplication suffix.
inline constexpr std::size_t kMaxSlugBytes  = 40;
/// A layout file larger than this is not one of ours. ImGui's text for every
/// POM2 window and dock node is a few KB; 1 MiB is generous.
inline constexpr std::size_t kMaxFileBytes  = std::size_t{1} << 20;

struct Snapshot {
    /// Display name, as the user typed it (sanitised). Empty for the
    /// "previous" slot.
    std::string name;
    /// Catalog command ids of the panels that were open.
    std::vector<std::string> openPanels;
    bool monitorFrame = true;   ///< Monitor II frame around the screen
    /// The Page Monitor's two-pane split, as the arrangement had it (a
    /// layout file keeps it; the presets leave it alone since French Touch
    /// Dev, the one preset that set it, was removed on 2026-11-30).
    bool pageMonitorSplit = true;
    bool pageMonitorVertical = false;
    /// Main window size in screen coordinates; 0 = leave the window alone
    /// (unknown, maximised, or the browser, whose canvas follows the page).
    int windowW = 0;
    int windowH = 0;
    /// ImGui's settings text, verbatim from SaveIniSettingsToMemory.
    std::string imguiIni;
};

/// The name the user typed, made safe to keep and show: control characters
/// become spaces, invalid UTF-8 is dropped, "##" (ImGui's label/ID marker,
/// which would hide the rest of the name in a menu) becomes "#", the ends
/// are trimmed and the whole is cut at kMaxNameBytes on a code-point
/// boundary. Empty when nothing printable is left.
std::string sanitizeName(const std::string& raw);

/// Two names that would be the same layout to a user: equal after
/// sanitising, compared case- and accent-blind ("Laptop" = "laptop",
/// "Écran" = "écran" = "Ecran" — which would also share a file name).
bool sameName(const std::string& a, const std::string& b);

/// The file stem for a name: ASCII lower-case letters and digits, every run
/// of anything else one '-', Latin-1 accented letters folded to their base
/// letter ("Écran portable" → "ecran-portable") — so the file name is
/// portable to every host file system and can never hold a path separator.
/// Never empty ("layout"), never starts with '_' or '-', never a Windows
/// reserved device name (CON, NUL, COM1…: "-layout" appended).
std::string slugFor(const std::string& name);

/// A slug this module could have produced — the gate before any slug from
/// outside (a palette id, a directory listing) becomes a path.
bool isValidSlug(const std::string& slug);

/// The file text. Line-based header, then ImGui's text after a marker line.
std::string serialize(const Snapshot& s);

/// Parse what serialize() wrote. False with `err` set on a file that is not
/// a POM2 layout, comes from a newer format, carries no ImGui text, or holds
/// a dock tree that cannot be built (dockTreeIsSound).
/// Unknown header keys are ignored, so a later POM2 may add some.
bool parse(const std::string& text, Snapshot& out, std::string& err);

/// One line of the `[Docking][Data]` section, as ImGui reads it.
struct DockLine {
    uint32_t id = 0;
    uint32_t parent = 0;  ///< 0 = a root (a floating node or a dock space)
    bool split = false;   ///< `Split=X` or `Split=Y`
};

/// Whether ImGui keeps a dock node for this line, and what the node is.
/// [D] Dear ImGui imgui.cpp DockSettingsHandler_ReadLine @ b334d19b (the
/// pinned docking commit, imgui_pin.env): the fields in a fixed order, read
/// with the same sscanf formats here — `DockNode`/`DockSpace`, `ID=0x%08X`,
/// optional `Parent=` (0 → no node), optional `Window=` (0 → no node), then a
/// root needs `Pos=%i,%i` and `Size=%i,%i` or ImGui keeps no node. A line it
/// skips defines nothing, so every reader of the dock tree here uses this one.
bool readDockLine(std::string_view line, DockLine& out);

/// ImGui's settings text with every window `DockId=` line removed whose
/// dock node the same text does not define in a line ImGui reads
/// (readDockLine: DockSettingsHandler_ReadLine @ b334d19b keeps no node for
/// `Parent=0`, `Window=0`, or a root without Pos and Size).
///
/// Why: loading settings while windows exist rebinds each LIVE window to its
/// saved node (DockContextBuildAddWindowsToNodes), and that function asserts
/// the node exists — then dereferences it, which in a release build (where
/// IM_ASSERT is compiled out) is a crash. ImGui's own rebuild never meets it
/// because it saves and reloads in one breath. A kept layout is older than
/// the windows: a panel closed when it was taken keeps the DockId of a node
/// that may have gone since, and a preset may have opened that panel. With
/// its stale DockId gone the window simply floats, as ImGui does for a
/// stale id on a window it creates.
std::string dropDanglingDockIds(const std::string& ini);

/// Whether the dock tree of an ImGui layout text is one ImGui can build: each
/// node named once, after its parent, and with two children when it is split,
/// none otherwise. ImGui only asserts it: in a release build a text cut in
/// half crashes it and a node that is its own parent hangs it. Lines and section
/// headers are read as ImGui reads them (a lone CR ends a line, `[Docking]
/// [Data]` is the docking section), so no tree it builds goes unchecked. A
/// text with no docking section is sound. parse() refuses a layout that is not.
bool dockTreeIsSound(const std::string& ini);

/// The text itself when its dock tree is sound, else the text without the tree
/// and without the windows' DockIds: every window floats, and the rest of the
/// file is kept. For imgui.ini, which is read at every launch.
std::string dropDamagedDocking(const std::string& ini);

/// ImGui layout text with the windows POM2 has RENAMED given their present
/// names. A window's name is its identity in imgui.ini and in a kept layout
/// (`[Window][<name>]` holds its place and its dock node), so a renamed
/// window would come up where a new one does and leave its old section
/// behind. Applied to every layout text before ImGui reads it: imgui.ini at
/// start-up, a personal layout when it is applied.
///   "CRT Settings (Composite NTSC)" -> "CRT Settings"   (2026-12-05: the
///   window serves every display mode, not the composite NTSC one alone)
std::string renameLegacyWindows(const std::string& ini);

/// One personal layout as listed.
struct Entry {
    std::string name;   ///< display name
    std::string slug;   ///< file stem; also the palette id's tail
};

/// Menu and palette order: by name, case- and accent-blind (an "É" sorts
/// with the "e"s, not after "z"), then by slug so two files claiming one
/// name keep a stable order.
void sortEntries(std::vector<Entry>& entries);

/// slugFor(name), with "-2", "-3"… appended while another entry holds it.
std::string uniqueSlug(const std::string& name, const std::vector<Entry>& existing);

const Entry* findByName(const std::vector<Entry>& entries, const std::string& name);
const Entry* findBySlug(const std::vector<Entry>& entries, const std::string& slug);

/// May `candidate` name the layout `selfSlug` (empty = a new one)?
enum class NameCheck {
    Ok,           ///< free
    Replaces,     ///< saving a NEW layout under it replaces that one (asked)
    Empty,        ///< nothing printable
    TakenByOther, ///< a rename onto another layout's name (refused)
};
NameCheck checkName(const std::vector<Entry>& entries, const std::string& candidate,
                    const std::string& selfSlug);

/// The layouts directory. Every write goes through writeFileAtomic
/// (AtomicFileReplace.h): a crash mid-save leaves the previous file whole.
class Store {
public:
    Store() = default;
    explicit Store(std::filesystem::path dir) : dir_(std::move(dir)) {}

    void setDirectory(std::filesystem::path dir) { dir_ = std::move(dir); }
    const std::filesystem::path& directory() const { return dir_; }
    /// False when no configuration directory could be found: personal
    /// layouts are then off, "Previous layout" still works in memory.
    bool usable() const { return !dir_.empty(); }

    /// Every readable personal layout, sorted. Reads each file's header only.
    std::vector<Entry> list() const;
    bool load(const std::string& slug, Snapshot& out, std::string& err) const;
    /// Keep `s` under s.name: replaces the layout of that name (its file and
    /// slug are kept, its name takes the new spelling), or adds one.
    bool save(const Snapshot& s, std::string& slugOut, std::string& err);
    /// Rename `slug`; the file moves to the new name's slug (written first,
    /// the old one removed after, so a failure loses nothing).
    bool rename(const std::string& slug, const std::string& newName,
                std::string& newSlugOut, std::string& err);
    bool remove(const std::string& slug, std::string& err);

    bool saveUndo(const Snapshot& s, std::string& err);
    bool loadUndo(Snapshot& out) const;

    std::filesystem::path pathFor(const std::string& stem) const;

private:
    bool readFile(const std::filesystem::path& p, std::string& text,
                  std::string& err) const;
    bool writeText(const std::filesystem::path& p, const std::string& text,
                   std::string& err, bool replaceExisting = true);

    std::filesystem::path dir_;
};

/// The one "previous" arrangement. One slot, not a history: the request was
/// "come back to the layout I had", and a single slot that swaps is what
/// lets the user compare two arrangements with one menu item.
class UndoSlot {
public:
    bool has() const { return previous_.has_value(); }
    const Snapshot* peek() const { return previous_ ? &*previous_ : nullptr; }
    /// A preset or a saved layout is about to replace `current`.
    void remember(Snapshot current) { previous_ = std::move(current); }
    /// "Previous layout": returns what to apply, and `current` becomes the
    /// previous one — so choosing it again swaps back. Empty when there is
    /// nothing kept (and `current` is then not stored either).
    std::optional<Snapshot> swap(Snapshot current);
    void clear() { previous_.reset(); }

private:
    std::optional<Snapshot> previous_;
};

/// The name dialog of View ▸ Layout (save as, rename, delete). Plain data;
/// drawn by MainWindow_Layouts.cpp.
enum class Dialog { None, SaveAs, Rename, Delete };
struct DialogState {
    Dialog kind = Dialog::None;
    bool   openRequested = false;
    std::string slug;                            ///< the layout renamed / deleted
    std::array<char, kMaxNameBytes + 1> buf{};   ///< the name being typed
};

/// Everything MainWindow keeps about layouts, in one by-value member.
struct State {
    Store store;
    UndoSlot undo;
    /// A layout waiting for the next frame boundary (MainWindow::beforeNewFrame).
    std::optional<Snapshot> pending;
    std::vector<Entry> entries;   ///< cache of store.list()
    bool started = false;         ///< directory resolved, kept "previous" read
    DialogState dialog;
};

} // namespace pom2::layouts

#endif // POM2_USER_LAYOUTS_H
