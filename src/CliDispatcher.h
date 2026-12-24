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

// CliDispatcher — parses POM2's command line into a CliPlan. Inspired by
// POM1's 3-phase parser, narrowed to Apple II / II+ verbs.
//
//   Phase A (boot)       : preset, --speed/--cpu-max, initial tape path,
//                          save-tape path.
//   Phase B (before the first frame): main() applies the speed override,
//                          the display mode, the tape and the //c+ 3.5"
//                          mounts on the live emulator, before the render loop.
//   Phase C (deferred)   : --load [bank:][addr:]file, --run addr, --break addr,
//                          a --mount written after a --session-load (a disk
//                          swapped into the restored drive),
//                          --paste, --step, --trace-brk, --play/--rec/--rewind,
//                          snapshot/session save and load, --stop,
//                          --beam-view, and a --printer-port or --35-diskN
//                          written after a --session-load. Fires after a
//                          short settling period, in COMMAND-LINE ORDER — so
//                          a `--snapshot-load x --run 300` does the restore
//                          first because it was typed first, not because of
//                          any phase split. (This comment used to place
//                          --snapshot-load in Phase A; the parser has always
//                          pushed it as a deferred action like the others.)
//                          --step queues work; the runner does not wait for
//                          its completion before submitting the next action.
//                          From the first --session-load / --snapshot-load /
//                          --load to the --run or --step after it, the CPU
//                          worker is parked (ProgramLoad.h, MachineHold): the
//                          restored machine runs nothing before the new
//                          program lands and the jump is taken (with --stop
//                          anywhere on the line, from the first action to
//                          the end; a deferred --mount parks it too).
//
// Every parser is dependency-free for unit testing — pass argv,
// receive std::optional<CliPlan>.

#ifndef POM2_CLI_DISPATCHER_H
#define POM2_CLI_DISPATCHER_H

#include "DebugAddress.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class EmulationController;

namespace pom2 {

/// Save-tape format hint. NoHint defers to the path's file extension.
enum class CliSaveTapeFormat { NoHint, Aci, Wav };

/// Initial hi-res rendering mode. NoHint leaves the Apple2Display default
/// (Color NTSC) untouched. The other values mirror Apple2Display::HiResMode
/// without making this header depend on the display class.
enum class CliDisplayMode {
    NoHint,
    ColorNTSC,
    ChatMauveRGB,
    MonoWhite,
    MonoGreen,
    MonoAmber,
};

/// Apple II preset. Maps 1:1 to `pom2::SystemProfile` plus a `Default`
/// sentinel meaning "use the persisted/profile-default selection from
/// Settings". When non-Default, the CliDispatcher commands the MainWindow
/// to apply that profile via `MainWindow::applyProfile(...)` during
/// Phase A boot.
enum class CliPreset {
    Default,
    AppleII,            // → pom2::SystemProfile::AppleII
    AppleIIPlus,        // → pom2::SystemProfile::AppleIIPlus
    AppleIIeUnenhanced, // → pom2::SystemProfile::AppleIIeUnenhanced (1983 NMOS)
    AppleIIe,           // → pom2::SystemProfile::AppleIIe
    AppleIIc,       // → pom2::SystemProfile::AppleIIc
    AppleIIcPlus,   // → pom2::SystemProfile::AppleIIcPlus
    AppleIIePAL,    // → pom2::SystemProfile::AppleIIePAL (50 Hz)
    AppleIIcPAL,    // → pom2::SystemProfile::AppleIIcPAL (Le Chat Mauve)
    AppleIIeUnenhancedPAL, // → SystemProfile::AppleIIeUnenhancedPAL
                           //   (NMOS 6502 + 50 Hz — the French Touch machine)
};

/// One deferred action consumed in Phase C, in CLI order.
struct CliAction {
    enum class Kind {
        Load,          // addressI + pathS  : store the file at addressI (-1: the
                       //                     address its name's #06AAAA tag gives)
        Run,           // addressI          : setProgramCounter + start running
        Break,         // addressI          : debugger breakpoint (any bank)
        Stop,          // (no args)         : the sequence ENDS stopped, Debugger
                       //                     open; wherever written (CliRunner)
        Paste,         // pathS             : feed file content as keystrokes (≤ 4096)
        Step,          // countI            : single-step countI times
        TraceBrk,      // (no args)         : enable BRK trace dump
        BeamView,      // (no args)         : show the tube at this cycle (Memory.h)
        PlayTape,      // (no args)         : cassette PLAY
        RecTape,       // (no args)         : cassette REC arm
        RewindTape,    // (no args)         : cassette REW
        SnapshotSave,  // pathS             : write current state to .snap
        SnapshotLoad,  // pathS             : restore from .snap
        SessionSave,   // pathS             : save supported machine/cards/media
        SessionLoad,   // pathS             : restore a .pom2session bundle
        Mount,         // slotI driveI pathS: a `--mount` (or `--35-diskN`, slot 0)
                       //                     AFTER a --session-load: swap the
                       //                     restored drive's medium
        PrinterPort,   // pathS (the spec)  : a `--printer-port` AFTER a
                       //                     --session-load: set on the restored
                       //                     card (the load rebuilds the card)
    };

    Kind        kind;
    int         addressI = 0;
    int         countI   = 0;
    int         slotI    = 0;   // Mount: 1-7, or 0 = the //c+ on-board 3.5" drives
    int         driveI   = 0;   // Mount: 1-based, as in sNdM / --35-diskN
    bool        recordPaths = true;   // SessionSave: false = --session-save-no-paths
    bool        reopenDisks = false;  // SessionLoad: --session-reopen-disks
    /// SessionLoad: 0 auto (an empty debugger takes the session's, else it is
    /// kept), 1 --session-keep-debugger, 2 --session-replace-debugger.
    int         debuggerMode = 0;
    /// Load: the bank the command line named (`--load lc2:D000:file`), Any
    /// when none — docs/debugger-banks.md's syntax, ProgramImage::bank.
    pom2::DebugBank bank{};
    std::string pathS;
};

struct CliPlan {
    // Phase A — read by main() / MainWindow constructor.
    CliPreset                       preset = CliPreset::Default;
    std::string                     configProfile;
    bool                            cpuMax = false;
    bool                            watchDisks = false;   ///< `--watch-disks`: RebuiltDiskWatch.h
    /// `--ii-plus`: ignore `roms/apple2e.rom` even when present and force
    /// II+ mode. Useful for software that boots cleanly under the legacy
    /// 12 KB ROM but trips a still-unresolved IIe-paging bug under the
    /// 16 KB Enhanced ROM.
    bool                            forceIIPlus = false;

    /// Positional disk image (first non-flag argument). When set, main()
    /// mounts it into the matching slot — 5.25" Disk II / 800K 3.5" /
    /// ProDOS HDV, picked by `classifyDiskForSlot` — and boots from it
    /// once the worker thread + first frame have settled. Works in both
    /// GUI and `--kiosk` mode.
    bool                            tnfsOpenLegacy = false;
    std::string                     bootDiskPath;

    /// `--prodos-folder <path>` synthesises a /HOST/ ProDOS block volume
    /// from a host directory (sync back is a separate opt-in) and mounts
    /// it — drive 1 of an HDV card, or drive 2 beside a positional HDV. It
    /// has no boot blocks, so nothing boots from it.
    std::string                     prodosFolderPath;

    /// `--kiosk`: launch chrome-free, full-screen, with no menus/panels —
    /// only the Apple II screen. Implies the positional disk auto-boot
    /// above. Ctrl+Alt+F, F10 or the in-kiosk menu return to the windowed GUI;
    /// the in-kiosk menu's Quit or the OS (Alt-F4 / WM) closes the window.
    bool                            kiosk = false;
    bool                            aiControl = false;
    int                             aiControlPort = 6503;

    /// `--fujinet[=PORT]` / `--fujinet-serial[=DEVICE]` / `--fujinet-slot N`.
    /// Plug a FujiNet relay card and arm its link before the machine boots,
    /// so an autostart scan can find a FujiNet on the first try. `fujiNetSlot`
    /// defaults to 7 — the slot the //e scans before the Disk II in slot 6,
    /// which is what makes a machine with a FujiNet attached boot straight
    /// into its CONFIG.
    ///
    /// The serial form's DEVICE may be omitted, meaning "auto": take the only
    /// candidate if there is exactly one, and otherwise stay idle rather than
    /// guessing — opening the wrong device drives DTR/RTS at whatever else is
    /// plugged in.
    /// `fujiNetSlot` is only a PREFERENCE unless the user typed
    /// `--fujinet-slot`. Slot 7's first-run default card is the Le Chat Mauve,
    /// so a bare `--fujinet` on a stock configuration would otherwise always
    /// be refused for a slot the user never asked for. When the preference is
    /// taken, POM2 falls back to the first free slot (7→1) instead — the
    /// behaviour docs/fujinet_plan.md §"CLI" specifies. An EXPLICIT
    /// `--fujinet-slot N` that is occupied stays a hard error.
    enum class FujiNetTransport { None, Tcp, Serial };
    FujiNetTransport                fujiNet = FujiNetTransport::None;
    int                             fujiNetPort = 1985;
    std::string                     fujiNetSerialPath;
    int                             fujiNetSlot = 7;
    bool                            fujiNetSlotExplicit = false;

    /// `--slot N=KEY` (repeatable): put catalog card KEY in slot N before
    /// the machine boots, exactly as Slot Config's Apply does — so it is
    /// persisted like any Apply (a `--kiosk` session keeps it to itself).
    /// KEY "empty" empties the slot (stored here as ""; a bare "N=" is
    /// refused by the parser). Validated against the card
    /// catalogue in main(), which owns it.
    std::vector<std::pair<int, std::string>> slotCards;
    /// `--printer-port SLOT:k=v,...` (repeatable), applied once the machine
    /// is built: the printer side of a slot — SSC DIP banks, cable, printer
    /// tap; Grappler+ SELECT / PAPER EMPTY / printer present. Option language:
    /// PrinterPortControl.h.
    std::vector<std::string>        printerPortSpecs;

    std::optional<int>              executionSpeed;        // cycles/frame
    std::string                     initialTapePath;       // --tape <path>
    bool                            initialTapeAutoPlay = false;
    std::string                     saveTapePath;          // --save-tape <path>
    CliSaveTapeFormat               saveTapeFormat = CliSaveTapeFormat::NoHint;
    CliDisplayMode                  displayMode = CliDisplayMode::NoHint;

    /// `--35-disk1/2/3 <path>` — mount an 800K Sony 3.5" image into the
    /// on-board drive (--35-disk1), external drive 1 (--35-disk2) or
    /// external drive 2 (--35-disk3). Only takes effect on the //c+ profile;
    /// other profiles log a warning and ignore. Empty = no mount.
    std::string                     disk35Internal;
    std::string                     disk35External;
    std::string                     disk35ExternalSecond;

    /// `--blank-disk [<drive>:]<path>` — put a diskette that has NEVER been
    /// formatted into the Disk II. `drive` is 1 or 2 and defaults to **2**:
    /// drive 1 usually holds what you booted, and the disk you format is the
    /// other one, which is also what `INIT HELLO,D2` says.
    ///
    /// NOT the same as passing an empty image: every loader nibblizes on
    /// insert, so a file of zeros mounts as a formatted disk whose 560
    /// sectors hold zeros and which CATALOGs fine. This one has no address
    /// fields at all — it reads as I/O ERROR until the guest formats it, and
    /// the format writes the fields onto virgin surface
    /// (`DiskImage::eraseSurface`).
    ///
    /// `<path>` is CREATED and the flag is REFUSED if it already exists: a
    /// blank disk landing on a name the user already has is how somebody's
    /// only copy becomes 143 KB of zeros. It is also where write-back lands
    /// once the guest has formatted the disk.
    ///
    /// The unformatted state is NOT persistable — a .dsk cannot say "no
    /// address field here" — so a session that ends before the guest
    /// formats the disk comes back with an ordinary formatted-to-zeros
    /// image in the drive. Pass the flag again (on a new name) to get a
    /// virgin surface back.
    std::string                     blankDiskPath;
    /// 0 = drive 1, 1 = drive 2 (the default).
    int                             blankDiskDrive = 1;

    /// `--mount sNdM:<path>` (repeatable, WASM-004): put an image in slot N,
    /// drive M — Apple2TS's drive naming, the browser's per-drive link
    /// parameters — AFTER the positional disk booted, without booting it.
    /// Drive 1-2 on a Disk II, 1-14 on a SmartPort chain.
    /// A `--mount` written AFTER a `--session-load` is not here: it becomes a
    /// deferred CliAction::Kind::Mount, run in order once the session is
    /// restored (the disk swapped under the restored drive).
    struct Mount { int slot = 0; int drive = 0; std::string path; };
    std::vector<Mount>              mounts;

    /// `--rgb-card-invert-bit7` — Le Chat Mauve / Video-7 RGB-card
    /// Dragon-Wars-compat toggle. XORs bit 7 of every Chat Mauve
    /// DHGR-Mixed source byte at decode time (not single HGR's bank bit), restoring the intended
    /// rendering for software that encoded the brevet bit-7 selector with
    /// the opposite polarity. Mirrors AppleWin's flag of the same name.
    /// `std::nullopt` = leave the persisted value alone.
    std::optional<bool>             rgbCardInvertBit7;

    /// `--symbols <file>` / `--source-map <file>`: the Debugger's label file
    /// and source map (an ACME label file and report, a cc65 .dbg, ...),
    /// loaded before the first frame by MainWindow::prepareDebuggerFromCli.
    std::string                     symbolsPath;
    std::string                     sourceMapPath;

    // Phase C.
    std::vector<CliAction>          deferredActions;
};

/// Parse argv. Returns:
///   * `std::nullopt` and prints to stderr on parse error (caller exits ≠0).
///   * Populated CliPlan otherwise.
///
/// `helpRequestedOut` is set to true if `--help` / `-h` was seen — the
/// usage was printed and the caller should exit 0 without continuing.
std::optional<CliPlan> parseCli(int argc, char* argv[], bool& helpRequestedOut);

/// Anchor the plan's relative file paths to the launch directory. Called
/// before glfwInit: inside a macOS .app bundle GLFW chdirs to
/// Contents/Resources (the resource search relies on it), after which
/// `POM2.app/Contents/MacOS/POM2 game.dsk` was "not found" and
/// `--snapshot-save x.snap` wrote into the bundle.
void absolutizeCliPaths(CliPlan& plan);

/// Run every Phase-C action in `plan.deferredActions`, in order. Errors
/// are logged; the first fatal error short-circuits the rest.
void runDeferredActions(const std::vector<CliAction>& actions,
                        EmulationController& emu);

/// Build a save-tape path honouring `--save-tape-format` when the path
/// has no recognisable extension. Used by main() before handing the path
/// to the cassette device.
std::string resolveSaveTapePath(const std::string& path, CliSaveTapeFormat hint);

} // namespace pom2

#endif // POM2_CLI_DISPATCHER_H
