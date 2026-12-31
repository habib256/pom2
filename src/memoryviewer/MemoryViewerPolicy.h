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

// MemoryViewerPolicy — the Memory Viewer's decisions, with no ImGui in them.
//
// Grouik's request (2026-11-30): several Memory Viewers at once, a code view
// that is the Debugger's listing but stays where it was put, and a wheel that
// moves the view by a few LINES instead of whole blocks. The drawing is
// MemoryViewer_ImGui.cpp; what can be got wrong without drawing anything is
// here, where `memory_viewer_policy` reaches it — the same split as
// KeyChord.h, CardShortcutMenu.h and DisasmNavigation.h:
//
//   * row arithmetic: a row origin stepped by lines across the $FFFF wrap,
//     the bytes a row when the width is "fit";
//   * the range a drag selects, the back / forward history of followed
//     pointers, what "follow PC / SP / ($zp)" points at;
//   * which byte of which bank a view shows (the CPU's view, or one physical
//     bank — main, an aux / RamWorks bank, a language-card bank, the ROM, a
//     slot's ROM) and which bytes may be edited;
//   * the Apple II text attribute of a byte (normal, inverse, flashing,
//     MouseText) for the text column;
//   * "changed": the Watch window's rule, for 64 KiB;
//   * the pool of viewers — which one "New Memory Viewer" opens, which one an
//     entry point elsewhere ("show in the Memory Viewer") goes to — and the
//     text each viewer's choices persist as (`memory_viewer_state`).
//
// ── Why a fixed pool of eight ────────────────────────────────────────────
// ImGui's docking keys every window by its name, and so does imgui.ini, and
// so does a personal layout (UserLayouts.h: ImGui's settings text plus the
// catalog ids of the open panels). Eight catalogued windows with fixed names
// ("Memory viewer", "Memory viewer 2" … "Memory viewer 8") dock, tab, close
// and come back where they were with no new mechanism: the panel registry
// already persists, captures and restores every catalogued panel. An
// unbounded list of windows created at run time would need its own naming,
// its own persistence, and a layout format that says how many there were.
// Eight is more than a laptop screen shows at once.

#ifndef POM2_MEMORY_VIEWER_POLICY_H
#define POM2_MEMORY_VIEWER_POLICY_H

#include "DebugAddress.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pom2::memview {

inline constexpr int kViewerCount = 8;

/// The window identity of viewer `index` (0-7): "Memory viewer" (the one
/// window there used to be, so its docked place and imgui.ini entry carry
/// over), then "Memory viewer 2" … "Memory viewer 8". The title shown may
/// say more; ImGui keys the window, its dock and its settings on this part
/// alone ("title###id"), and the layout presets dock it by this name.
const char* windowId(int index);

/// Rows the wheel moves per notch: the Debugger's listing moves three
/// instructions, a text editor three lines.
inline constexpr int kWheelRowsPerNotch = 3;

// ── Rows ────────────────────────────────────────────────────────────────
//
// A row holds a power of two of bytes (4 to 64), so rows tile the 64 KiB
// exactly and a view that wraps past $FFFF lands on $0000 on a row boundary.

/// Smallest and largest row "fit" may choose.
inline constexpr int kFitMin = 4;
inline constexpr int kFitMax = 64;

/// A width the view may use: one of 4, 8, 16, 32, 64. Anything else
/// (a hand-edited setting) becomes 16.
int sanitizeRowWidth(int bytesPerRow);

/// The first byte of the row holding `addr`.
uint16_t alignRow(uint16_t addr, int bytesPerRow);

/// A row origin moved by `rows` rows (negative = up), wrapping at $FFFF.
uint16_t stepRows(uint16_t top, int rows, int bytesPerRow);

/// Characters a row takes in the fixed-pitch font: the address column
/// (`addrChars`) and two blanks, "XX " per byte with one more blank between
/// groups of eight, and — with the text column — a blank and one character
/// per byte.
int rowChars(int bytesPerRow, int addrChars, bool text);

/// The widest row (a power of two, kFitMin..kFitMax) that fits in
/// `charsAvailable` characters; kFitMin when none does.
int fitBytesPerRow(int charsAvailable, int addrChars, bool text);

/// The origin that keeps `addr` on screen: unchanged when it already shows
/// in the `visibleRows` rows from `top`, else the nearest origin that shows
/// it (scrolled by rows, never re-centred).
uint16_t keepVisible(uint16_t top, int visibleRows, int bytesPerRow, uint16_t addr);

/// Whole rows (or instructions) the wheel asks for: `wheel` is ImGui's
/// MouseWheel (positive = away from the user = up), `accum` carries the
/// fraction a trackpad sends between notches. Positive = down the memory.
int wheelSteps(float& accum, float wheel, int perNotch = kWheelRowsPerNotch);

// ── Selection ───────────────────────────────────────────────────────────

/// A run of bytes chosen by a click and a drag (or Shift+click). No wrap:
/// it is the bytes between the two ends, whichever was clicked first.
struct Selection {
    bool     active = false;
    uint16_t anchor = 0;   ///< where the click was
    uint16_t end    = 0;   ///< where the drag is
    uint16_t first() const { return anchor < end ? anchor : end; }
    uint16_t last()  const { return anchor < end ? end : anchor; }
    /// 1 to 65536.
    int  length() const { return active ? static_cast<int>(last()) - first() + 1 : 0; }
    bool contains(uint16_t a) const { return active && a >= first() && a <= last(); }
};

/// "start $2000  end $20FF  length $0100 (256)" — the status line.
std::string selectionText(const Selection& s);

// ── Pointers and the history they make ───────────────────────────────────

/// The 16-bit little-endian word at `addr` of a 64 KiB view (wraps).
uint16_t wordAt(const uint8_t* view64k, uint16_t addr);

/// Where a followed register points, from the CPU's view.
enum class Follow : uint8_t { None, Pc, Sp, ZpPointer };
/// PC → PC; SP → $0100+SP; ZpPointer → the word at $zp (wrapping in the
/// zero page, as the 6502's (zp),Y does). False for None.
bool followTarget(Follow follow, uint16_t pc, uint8_t sp, uint8_t zp,
                  const uint8_t* cpuView64k, uint16_t& out);

/// Back / forward through the places a viewer was sent to (a followed
/// pointer, Go to, an operand) — a browser's two stacks, capped.
class History {
public:
    static constexpr std::size_t kMax = 64;
    /// Leaving `from` for somewhere else: `from` goes on the back stack and
    /// the forward stack is emptied.
    void visit(DebugAddress from);
    /// Where Back goes from `current` (which then goes forward); false
    /// when there is nowhere.
    bool back(DebugAddress current, DebugAddress& to);
    bool forward(DebugAddress current, DebugAddress& to);
    bool canBack() const { return !back_.empty(); }
    bool canForward() const { return !forward_.empty(); }
    void clear() { back_.clear(); forward_.clear(); }

private:
    std::vector<DebugAddress> back_, forward_;
};

// ── What a view shows: the CPU's view, or one physical bank ──────────────
//
// A source is a DebugBank (DebugAddress.h), the same names the address
// column, the breakpoints and docs/debugger-banks.md use:
//   *          what the CPU fetches now (Memory::snapshotCpuView)
//   main       motherboard RAM, $0000-$BFFF
//   auxN       aux / RamWorks bank N, $0000-$BFFF
//   lc1, lc2   the motherboard language card with that $D000 bank
//              ($D000-$DFFF), and its $E000-$FFFF (shown as lc0)
//   auxNlc1/2  the same on aux / RamWorks bank N (ALTZP's language card)
//   rom0       the motherboard ROM: the //e internal $C100-$CFFF, $D000-$FFFF
//   slotN      slot N's ROM page $Cn00-$CnFF and its $C800-$CFFE window,
//              as far as the card can show it without an action
// and, from the toolbar's boxes, several of them at once (sourceText).

/// A source this viewer can show (index / segment in range).
bool validSource(const DebugBank& source);
/// Whether `source` has a byte at `addr` at all.
bool sourceCovers(const DebugBank& source, uint16_t addr);
/// The toolbar's boxes (Grouik, 2026-12-31), as the switches a //e program
/// throws: which RAM ($0200-$BFFF), which $D000 bank of the language card (0:
/// none), and ALTZP, which picks the side of the zero page, the stack and the
/// language card. Without `ram` the zero page is not shown either.
struct Switches {
    enum class Ram : uint8_t { None, Main, Aux };
    Ram ram = Ram::None;
    uint8_t lc = 0;
    bool altzp = false;
};
/// The boxes `source` ticks; all clear for the CPU view, the ROM, a slot.
/// `auxN` alone is the whole bank, its own zero page included: ALTZP ticked.
Switches switchesOf(const DebugBank& source);
/// The source those boxes give (Any when all are clear), a bank of its own when
/// it is one, else DebugBank::Mixed. `auxIndex`: the RamWorks bank.
DebugBank sourceOf(const Switches& switches, uint8_t auxIndex);
/// The one bank behind `addr` of a source: itself unless it is a mix.
DebugBank sourcePart(const DebugBank& source, uint16_t addr);
/// Whether some of it is aux / RamWorks memory (bank `index`).
bool usesAux(const DebugBank& source);
/// The name in the title and the settings: DebugBank::text(), or for a mix
/// `main+lc1`, `aux0+lc2+altzp`, `aux0+mainzp`. parseSource reads it back.
std::string sourceText(const DebugBank& source);
bool parseSource(std::string_view text, DebugBank& out);
/// The source that shows the cell `at` names, the CPU view (Any) when none
/// does; `current` itself when it shows that cell. `lc0` ($E000-$FFFF) goes
/// under the $D000 bank `current` has.
DebugBank sourceFor(DebugAddress at, const DebugBank& current);
/// The first address `source` has a byte at (its own ROM page for a slot).
uint16_t sourceFirst(const DebugBank& source);
/// Whether the snapshot contains a readable byte. `known` is the optional
/// per-address mask for a physical source. The CPU's I/O page is unreadable.
bool readable(const DebugBank& source, const uint8_t* known, uint16_t addr);

/// Search the 64 KiB snapshot from `start` (inclusive), wrapping the scan
/// once in either direction. A match itself cannot cross $FFFF.
bool findBytes(const uint8_t* bytes, const uint8_t* known, const DebugBank& source,
               const std::vector<uint8_t>& needle, bool appleText, uint16_t start,
               bool backwards, uint16_t& result);
/// The bank the address column names for `addr` of a physical source
/// (lc1 at $D000, lc0 at $E000). For the CPU's view, the caller asks
/// Memory::debugBank.
DebugBank sourceBankAt(const DebugBank& source, uint16_t addr);
/// For a language-card source: the cell in the layout of
/// Memory::lcPhysicalPeek / auxPhysicalPeek ($C000-$CFFF = $D000 bank 1,
/// $D000-$DFFF = $D000 bank 2, $E000-$FFFF itself).
uint16_t languageCardCell(const DebugBank& source, uint16_t addr);
/// The combo's wording: "CPU view", "main RAM", "aux bank 3", "LC bank 2
/// (main)", "ROM", "slot 6 ROM".
std::string sourceLabel(const DebugBank& source);

/// May the byte at `addr` be typed over? Only in the CPU's view (the edit
/// is a store through the CPU's own mapping, Debugger::patchMemory), and
/// never in $C000-$CFFF: a store there is a soft switch or a card's
/// register — an action, not an edit.
bool editable(const DebugBank& source, uint16_t addr);

// ── The text column ─────────────────────────────────────────────────────

/// How the Apple II's text video shows a byte (the primary character set;
/// ALTCHAR on a //e swaps flashing for MouseText and inverse lowercase).
enum class TextStyle : uint8_t { Normal, Inverse, Flash, MouseText };
TextStyle appleTextStyle(uint8_t byte, bool altCharset);

// ── "Changed" ───────────────────────────────────────────────────────────

/// The Watch window's rule (Debugger_ImGui_Watch.cpp), for a whole view:
/// stopped, a byte is changed when it differs from what it held at the stop
/// BEFORE this one — "break at A, Run, break at B" shows what moved between
/// A and B, a step what that instruction changed. Running, a byte that
/// changed since the previous frame stays marked for `kRunningFrames`
/// interface frames, so a single store is seen (host UI time: nothing here
/// reaches the guest).
class ChangeTracker {
public:
    static constexpr uint16_t kRunningFrames = 45;   // ~0.75 s at 60 fps
    /// One interface frame's bytes of the viewed source, 64 KiB, and the
    /// machine's cycle counter (a new count while stopped = a new stop).
    void observe(const uint8_t* view64k, bool running, uint64_t cycles);
    /// Marked: changed by the rule above.
    bool changed(uint16_t addr) const;
    /// Forget everything (the source changed, the viewer was hidden).
    void reset() { primed_ = false; }

private:
    bool primed_ = false;
    bool running_ = false;
    uint64_t stopCycles_ = 0;
    std::vector<uint8_t> before_, stopped_, now_, highlightFrames_;
};

/// A reference captured from one viewer's bank and optional selection.
/// Only bytes readable in both snapshots count as changes.
class Comparison {
public:
    void capture(const uint8_t* view, const uint8_t* known, DebugBank source, Selection selection = {});
    void refresh(const uint8_t* view, const uint8_t* known, DebugBank source);
    void clear();
    bool hasReference() const { return !saved_.empty(); }
    bool appliesTo(DebugBank source) const { return hasReference() && source == source_; }
    DebugBank source() const { return source_; }
    Selection range() const { return range_; }
    std::size_t count() const { return changed_.size(); }
    std::optional<uint8_t> previousValue(uint16_t addr) const;
    std::optional<uint16_t> next(uint16_t from, bool backwards) const;

private:
    DebugBank source_;
    Selection range_;
    std::vector<uint8_t> saved_, known_;
    std::vector<uint16_t> changed_;
};

// ── The pool ────────────────────────────────────────────────────────────

/// What each viewer keeps across launches.
enum class Mode : uint8_t { Hex, Code };
struct ViewerSettings {
    Mode      mode   = Mode::Hex;
    DebugBank source{};             ///< Any = the CPU's view
    uint16_t  addr   = 0;           ///< the view's top (hex) / its anchor (code)
    int       width  = 16;          ///< bytes a row; 0 = fit the window
    bool      text   = true;        ///< the text column
    Follow    follow = Follow::None;
    uint8_t   zp     = 0;           ///< for Follow::ZpPointer
    bool operator==(const ViewerSettings& o) const;
};
using ViewerArray = std::array<ViewerSettings, kViewerCount>;

/// "New Memory Viewer": the first one closed, -1 when all eight are open.
int firstClosed(const std::array<bool, kViewerCount>& open);
/// Where "show $xxxx in the Memory Viewer" goes: the one focused last when
/// it is open, else the first one open, else -1 (the caller opens viewer 0).
int showTarget(const std::array<bool, kViewerCount>& open, int lastFocused);

/// The settings value: one entry per viewer that differs from the default,
/// `index:mode,source,addr,width,text,follow,zp` joined by ';'
/// (`2:code,*,C600,16,1,none,00`). Its own text, like the Watch list's, so a
/// later field is appended without breaking an older reader.
std::string serialize(const ViewerArray& viewers);
/// Read it back. An entry that does not parse leaves that viewer at its
/// default; unknown trailing fields are ignored.
ViewerArray parse(std::string_view text);

} // namespace pom2::memview

#endif // POM2_MEMORY_VIEWER_POLICY_H
