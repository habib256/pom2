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

// PanelCatalog — the ONE list of POM2's dockable panels.
//
// ── Why this file exists ─────────────────────────────────────────────────
// Every panel used to be described in six places at once, and the count is
// the argument: 32 lines to load its visibility, 32 to save it, 38 to offer
// it in the command palette, 38 more to dispatch that command, 37 menu rows,
// and a 28-assignment block that hides "every" panel on the browser build.
// Six hand-kept lists over 38 panels, none of them checkable against the
// others. The predictable failures had all already happened:
//
//   * seven panels were in the palette but had no settings key, so the user
//     opened them and they were gone next launch;
//   * the WASM chrome-light block hid 28 of the 39, silently missing every
//     panel added after it was written;
//   * the Help menu attached ROM Status's tooltip to the Abstraction Levels
//     row (two IsItemHovered blocks after the same MenuItem), so one row
//     showed the wrong tip and the other showed none.
//
// So the panel's *identity* — id, title, where it lives in the menu bar, the
// settings key, the tooltip, the shortcut — is declared here, once, as data.
// `PanelRegistry` binds each entry to its `bool` and its optional runtime
// bits (a label carrying a slot number, an availability predicate), and the
// menus, the palette, the palette's dispatch and the settings round-trip are
// all *derived* from that. Adding a panel is one row here plus one bind call.
//
// This is deliberately a table and not a self-registration mechanism: the
// command palette's own header makes the point for its non-panel commands and
// it holds here too — the value is that you can read the whole UI surface in
// one place. Self-registration scatters it back across 40 translation units.
//
// ── What is NOT here ─────────────────────────────────────────────────────
// The panels' rendering. Each panel still draws itself where it always did;
// this file says what a panel *is*, not what it looks like.

#ifndef POM2_PANEL_CATALOG_H
#define POM2_PANEL_CATALOG_H

#include <cstddef>

namespace pom2 {

/// Where a panel's row appears in the menu bar. The enum order is the order
/// the groups are drawn in, and the catalog below is sorted by it, so reading
/// the table top to bottom reads the menu bar left to right.
enum class PanelGroup {
    File,           ///< File menu
    Machine,        ///< Machine menu (Rewind); Slot Configuration is drawn at the head of Devices
    DevStorage,     ///< Devices ▸ Storage
    DevSound,       ///< Devices ▸ Sound
    DevInput,       ///< Devices ▸ Input
    DevPrinting,    ///< Devices ▸ Printers & serial
    DevNetwork,     ///< Devices ▸ Network
    DevGraphics,    ///< Devices ▸ Graphics cards (with the card shortcuts)
    DevOther,       ///< Devices ▸ Other cards
    Display,        ///< Display menu
    View,           ///< View menu
    Tools,          ///< Tools menu
    Help,           ///< Help menu
};

/// Every panel, as a compile-time handle. The ORDER here is irrelevant —
/// correspondence with the table below is by the explicit `PanelId` field in
/// each row, not by position, and `panelInfo()` looks it up. That is the
/// difference between two lists that must be kept in step (the thing this
/// whole file exists to stop) and one list with a typed index into it: a
/// missing or duplicated row is a compile error, not a runtime surprise.
enum class PanelId : std::size_t {
    DiskLibrary, SlotConfig,
    Media, Drives, FloppyEmu, Cassette, DiskII, Disk35, Hdv, SmartPort, FujiNet,
    Mockingboard, Phasor, EchoPlus, Mixer,
    Ssc, Ethernet, Printer, ImageWriter, ChatMauve, VidHD, Joystick, Keyboard,
    Rewind, Mouse, NoSlotClock,
    Crt, CardMonitor, Voxel, VoxelSettings,
    MemViewer, MemViewer2, MemViewer3, MemViewer4, MemViewer5, MemViewer6, MemViewer7,
    MemViewer8, Debugger, ScreenInspector, Watch, MemBar, MemBarH, MemGrid,
    MemHeatmap,
    HgrPaint, TextEditor, PageMonitor, HgrSprite, AyKeys, AdtProServer, AiControl,
    Welcome, RomStatus, Abstraction, DiskInspector,
    Count,
};

inline constexpr std::size_t kPanelCount = static_cast<std::size_t>(PanelId::Count);

/// Viewer `index` (0-7) of the Memory Viewer pool.
constexpr PanelId memoryViewerPanel(int index)
{
    return static_cast<PanelId>(static_cast<std::size_t>(PanelId::MemViewer) +
                                static_cast<std::size_t>(index < 0 || index > 7 ? 0 : index));
}
static_assert(static_cast<std::size_t>(PanelId::MemViewer8) -
              static_cast<std::size_t>(PanelId::MemViewer) == 7,
              "the eight Memory Viewers are consecutive enumerators");

struct PanelInfo {
    /// The compile-time handle. Everything that HOLDS a panel — the
    /// visibility array, `MainWindow::show()`, every call site that used to
    /// name a `bool showXxx` member — uses this, so a typo is a compile
    /// error rather than a panel that silently never opens.
    PanelId id;
    /// Command id: the string the palette dispatches and any future key
    /// binding names. It may not change once shipped, even when the title
    /// does — the enumerator above is for code, this is for config.
    const char* command;
    /// The one label. Menus and the palette both use it, which is the point:
    /// they used to carry different wordings for the same window ("Disk II
    /// drive" in the palette, "Disk II (slot 6)" in the menu).
    const char* title;
    PanelGroup  group;
    /// Settings key for "was it open last time", or nullptr for a panel that
    /// deliberately starts closed every session.
    const char* settingsKey;
    /// Menu accelerator text. Display only — the key itself is routed in
    /// MainWindow::render, not here.
    const char* shortcut;
    /// Menu tooltip. Written for somebody who has not opened the panel yet.
    const char* tip;
    /// Open on a fresh install (no settings file yet): disk library, slot
    /// configuration, the drive stack and the Apple keyboard.
    bool defaultOpen = false;
};

/// The tooltip of Memory Viewers 2-8 (shown wherever a list names them).
inline constexpr const char* kMoreViewersTip =
    "Another Memory Viewer: Tools > Memory > New Memory Viewer opens the next one free.";

// clang-format off
inline constexpr PanelInfo kPanelCatalog[] = {

// ── File ────────────────────────────────────────────────────────────────
{ PanelId::DiskLibrary, "panel.disklibrary", "Disk Library (all formats)", PanelGroup::File,
  "show_disk_library", nullptr,
  "Every disk image POM2 can read, in one browsable list.", /*defaultOpen=*/true },

// ── Machine ─────────────────────────────────────────────────────────────
{ PanelId::SlotConfig, "panel.slotconfig", "Slot Configuration...", PanelGroup::Machine,
  "show_slot_config", nullptr,
  "One card per slot; Apply restarts the machine with them. Built-in slots on the\n"
  "//c-class profiles are locked and say why.", /*defaultOpen=*/true },
{ PanelId::Rewind, "panel.rewind", "Rewind (time-travel)", PanelGroup::Machine,
  "show_rewind", "F6",
  "Scrub back through machine state. Hold F6 to rewind live." },

// ── Devices ▸ Storage ─────────────────────────────────────────────────────
{ PanelId::Drives, "panel.drives", "Drives", PanelGroup::DevStorage,
  "show_drives", nullptr,
  "All configured drives, stacked vertically with their mounted media and activity.", true },
{ PanelId::Media, "panel.media", "Internal Disks & Media...", PanelGroup::DevStorage,
  "show_media_panel", nullptr,
  "Every internal drive and mountable bay in one place. Mount / Insert /\n"
  "Eject act immediately — the card-per-slot list is Devices \xe2\x86\x92 Slot\n"
  "Configuration." },
{ PanelId::DiskII, "panel.diskii", "Disk II (slot 6)", PanelGroup::DevStorage,
  "show_disk_panel", nullptr,
  "5.25\" drive panel: insert / eject / write-protect, drive LEDs." },
{ PanelId::Disk35, "panel.disk35", "Disk 3.5\" (//c+ Sony drives)", PanelGroup::DevStorage,
  "show_disk35_panel", nullptr,
  "The //c Plus's 3.5\" Sony drives on its IWM (internal + two external).\n"
  "A SmartPort card's units are in SmartPort Configuration." },
{ PanelId::Hdv, "panel.hdv", "HDV", PanelGroup::DevStorage,
  "show_hdv_panel", nullptr,
  "ProDOS hard-disk image (.hdv/.2mg): mount / eject / boot." },
{ PanelId::SmartPort, "panel.smartport", "SmartPort Configuration", PanelGroup::DevStorage,
  "show_smartport_panel", nullptr,
  "SmartPort units behind a Liron-class card (3.5\" + HDV volumes)." },
{ PanelId::FloppyEmu, "panel.floppyemu", "Floppy Emu (BMOW)", PanelGroup::DevStorage,
  "show_floppy_emu", nullptr,
  "BMOW Floppy Emu: SD-card image browser + OLED, emulated." },
{ PanelId::Cassette, "panel.cassette", "Cassette deck", PanelGroup::DevStorage,
  "show_cassette", nullptr,
  "Load ACI/WAV/MP3/OGG/FLAC program tapes; save ACI/WAV on II/II+/IIe." },

// ── Devices ▸ Sound ───────────────────────────────────────────────────────
{ PanelId::Mixer, "panel.mixer", "Audio Mixer", PanelGroup::DevSound,
  "show_mixer", nullptr,
  "Per-source volume: speaker, Mockingboard/Phasor, speech, floppy." },
{ PanelId::Mockingboard, "panel.mockingboard", "Mockingboard (VIA + AY state)", PanelGroup::DevSound,
  "show_mockingboard", nullptr,
  "Mockingboard A/C: live 6522 VIA + AY-3-8910 PSG register view." },
{ PanelId::Phasor, "panel.phasor", "Phasor", PanelGroup::DevSound,
  "show_phasor", nullptr,
  "Applied Engineering Phasor: 2\xc3\x97 VIA, 4\xc3\x97 AY, mode soft-switch." },
{ PanelId::EchoPlus, "panel.echoplus", "Echo+", PanelGroup::DevSound,
  "show_echoplus", nullptr,
  "Echo/Cricket SSI263 speech chip state." },

// ── Devices ▸ Input ───────────────────────────────────────────────────────
{ PanelId::Keyboard, "panel.keyboard", "Apple Keyboard", PanelGroup::DevInput,
  "show_keyboard", nullptr,
  "Clickable keyboard with a skin selected for the active machine.\n"
  "Includes Open-Apple, Option/Solid-Apple and Reset controls.", /*defaultOpen=*/true },
{ PanelId::Joystick, "panel.joystick", "Joystick", PanelGroup::DevInput,
  "show_joystick", nullptr,
  "Analog paddles / joystick mapping + push-buttons." },
{ PanelId::Mouse, "panel.mouse", "Mouse Inspector", PanelGroup::DevInput,
  "show_mouse_inspector", nullptr,
  "Apple II Mouse Card state + host-cursor sync diagnostics." },

// ── Devices ▸ Printers & serial ───────────────────────────────────────────
{ PanelId::Printer, "panel.printer", "Parallel printer", PanelGroup::DevPrinting,
  "show_printer", nullptr,
  "Parallel printer card \xe2\x86\x92 text spool (.txt)." },
{ PanelId::ImageWriter, "panel.imagewriter", "ImageWriter II (printout)", PanelGroup::DevPrinting,
  "show_imagewriter", nullptr,
  "Rendered ImageWriter II output: pages, colour ribbon, PNG export." },
{ PanelId::Ssc, "panel.ssc", "Super Serial", PanelGroup::DevPrinting,
  "show_ssc", nullptr,
  "6551 ACIA serial port + telnet bridge (modem / printer)." },

// ── Devices ▸ Network ─────────────────────────────────────────────────────
{ PanelId::Ethernet, "panel.ethernet", "Ethernet", PanelGroup::DevNetwork,
  "show_ethernet", nullptr,
  "Uthernet I / II state: host transport, MAC, W5100 sockets." },
{ PanelId::FujiNet, "panel.fujinet", "FujiNet", PanelGroup::DevNetwork,
  "show_fujinet_panel", nullptr,
  "FujiNet relay: transport, attached devices and call counters." },

// ── Devices ▸ Graphics cards ──────────────────────────────────────────────
{ PanelId::ChatMauve, "panel.chatmauve", "Le Chat Mauve (slot 7)", PanelGroup::DevGraphics,
  "show_chatmauve", nullptr,
  "Le Chat Mauve RGB / Eve video card controls." },
{ PanelId::VidHD, "panel.vidhd", "VidHD Control Panel", PanelGroup::DevGraphics,
  "show_vidhd", nullptr,
  "The VidHD's Control Panel: Video Mode, Monochrome, scan-lines, borders\n"
  "(POM2 keeps them) and the screen colours (the card's registers, lost at\n"
  "power-off). Available while a VidHD is plugged." },

// ── Devices ▸ Other cards ─────────────────────────────────────────────────
{ PanelId::NoSlotClock, "panel.nsclock", "No-Slot Clock (DS1216E)", PanelGroup::DevOther,
  "show_nsclock", nullptr,
  "Dallas DS1216E real-time clock hidden under the Monitor ROM." },

// ── Display ─────────────────────────────────────────────────────────────
{ PanelId::Crt, "panel.crt", "CRT Settings (sliders)...", PanelGroup::Display,
  "show_ntsc", nullptr,
  "Scanlines, shadow mask, barrel, phosphor curve, persistence,\n"
  "brightness/contrast/saturation." },
{ PanelId::CardMonitor, "panel.cardmonitor", "Card Monitor (80-column card)...", PanelGroup::Display,
  "show_card_monitor", nullptr,
  "A Videoterm's (or UltraTerm's, VidHD's) picture in its own window, and\n"
  "what the main screen shows: the soft video switch, Apple video only or\n"
  "card video only. Apple video + this panel = two monitors." },
{ PanelId::Voxel, "panel.voxel", "3D voxel view", PanelGroup::Display,
  "show_3d_voxel", nullptr,
  "MicroM8-style cube renderer.\n"
  "Left-drag orbits, middle-drag pans, wheel zooms." },
{ PanelId::VoxelSettings, "panel.voxelset", "3D voxel settings...", PanelGroup::Display,
  "show_voxel_settings", nullptr,
  "Depth, colour pop, fill, anti-alias, mono, per-colour depth." },

// ── Tools ▸ Debugging and memory ──────────────────────────────────────────
// These five were the panels with no settings key: opening one and finding
// it gone next launch was not a decision, it was six lists disagreeing.
// They persist like the rest now.
{ PanelId::MemViewer, "panel.memviewer", "Memory viewer", PanelGroup::Tools,
  "show_memviewer", nullptr,
  "Memory as hex and Apple II text, or as the Debugger's listing that stays\n"
  "where you put it. The wheel moves it by lines; Tools > Memory > New Memory Viewer\n"
  "opens another (up to eight)." },
// Viewers 2-8: the same window, more of them (DebugCoordinator; why a pool of
// eight: MemoryViewerPolicy.h). Rows like any panel so the dock, imgui.ini,
// the settings and a personal layout keep each one; offered in no menu or
// palette list of their own — "New Memory Viewer" opens them.
{ PanelId::MemViewer2, "panel.memviewer2", "Memory viewer 2", PanelGroup::Tools, "show_memviewer2", nullptr, kMoreViewersTip },
{ PanelId::MemViewer3, "panel.memviewer3", "Memory viewer 3", PanelGroup::Tools, "show_memviewer3", nullptr, kMoreViewersTip },
{ PanelId::MemViewer4, "panel.memviewer4", "Memory viewer 4", PanelGroup::Tools, "show_memviewer4", nullptr, kMoreViewersTip },
{ PanelId::MemViewer5, "panel.memviewer5", "Memory viewer 5", PanelGroup::Tools, "show_memviewer5", nullptr, kMoreViewersTip },
{ PanelId::MemViewer6, "panel.memviewer6", "Memory viewer 6", PanelGroup::Tools, "show_memviewer6", nullptr, kMoreViewersTip },
{ PanelId::MemViewer7, "panel.memviewer7", "Memory viewer 7", PanelGroup::Tools, "show_memviewer7", nullptr, kMoreViewersTip },
{ PanelId::MemViewer8, "panel.memviewer8", "Memory viewer 8", PanelGroup::Tools, "show_memviewer8", nullptr, kMoreViewersTip },
{ PanelId::Debugger, "panel.debugger", "Debugger", PanelGroup::Tools,
  "show_debugger", nullptr,
  "Registers, disassembly, breakpoints on the PC and on memory reads /\n"
  "writes with conditions, and step / step-over / run-to-cursor." },
{ PanelId::ScreenInspector, "panel.screeninspector", "Beam Inspector", PanelGroup::Tools,
  "show_screen_inspector", nullptr,
  "The screen as really displayed: coordinates, mode, byte and address\n"
  "under the mouse, the beam, and a hi-res page saved as the beam read it." },
{ PanelId::Watch, "panel.watch", "Watch", PanelGroup::Tools,
  "show_watch", nullptr,
  "Addresses and the values they hold, live. Never stops the machine:\n"
  "for that, a memory breakpoint (BPMR / BPMW) in the Debugger." },
{ PanelId::MemBar, "panel.membar", "Bank Viewer - Vertical bar", PanelGroup::Tools,
  "show_membar", nullptr,
  "Read and write banks across CPU memory, shown vertically." },
{ PanelId::MemBarH, "panel.membarh", "Bank Viewer - Horizontal bar", PanelGroup::Tools,
  "show_membar_h", nullptr,
  "Read and write banks across CPU memory, shown horizontally." },
{ PanelId::MemGrid, "panel.memgrid", "Bank Viewer - Grid", PanelGroup::Tools,
  "show_memgrid", nullptr,
  "One cell per CPU page. Inspect its read bank, write bank and address range." },
{ PanelId::MemHeatmap, "panel.memheatmap", "Memory Heatmap", PanelGroup::Tools,
  "show_memheatmap", nullptr,
  "One pixel per byte: red written, blue read, green executed, fading\n"
  "with age. Open, every access takes the slow path; closed, it costs nothing." },

// ── Tools ───────────────────────────────────────────────────────────────
{ PanelId::HgrPaint, "panel.hgrpaint", "Paint Editor", PanelGroup::Tools,
  "show_hgr_paint", nullptr,
  "Paint directly into HGR/GR/DHGR/DLGR video RAM through the real NTSC\n"
  "pipeline (image import included), and text in your own fonts." },
{ PanelId::TextEditor, "panel.texteditor", "Text Editor", PanelGroup::Tools,
  "show_text_editor", nullptr,
  "Edit a TEXT page (40 or 80 columns) live in memory: type, stamp\n"
  "characters, copy blocks, and turn a picture into characters." },
// The display name is THIS string and nothing else: the window title, the
// menus and the palette read it (MainWindow_PageMonitor.cpp), and the window
// is identified by "###PageMonitor", so renaming it is a one-line change that
// keeps the docked place.
{ PanelId::PageMonitor, "panel.pagemonitor", "Page Inspector", PanelGroup::Tools,
  "show_page_monitor", nullptr,
  "The machine's video pages, live and read-only: two side by side, each\n"
  "the page on screen, the page not displayed, or any HGR / GR / DHGR /\n"
  "DLGR / TEXT page; the byte under the mouse in a tooltip." },
{ PanelId::DiskInspector, "panel.diskinspector", "Disk Inspector", PanelGroup::Tools,
  "show_disk_inspector", nullptr,
  "The tracks of a mounted 5.25\" disk, or both sides of a 3.5\", with the\n"
  "head on them; what a hard disk's blocks hold." },
{ PanelId::HgrSprite, "panel.hgrsprite", "HGR Sprite Editor", PanelGroup::Tools,
  "show_hgr_sprite", nullptr,
  "Draw HGR sprites on a scratch page, grab from / stamp to the live\n"
  "screen, export ca65 .byte tables." },
{ PanelId::AyKeys, "panel.aykeys", "AY Keyboard", PanelGroup::Tools,
  "show_ay_keys", nullptr,
  "A piano on an AY-3-8910, and a PT3 / VGM / YM player, through POM2's\n"
  "own Mockingboard synthesis on private chips: no card, no running\n"
  "machine needed. The registers show live; the notes light up." },
{ PanelId::AdtProServer, "panel.adtpro", "ADTPro Server", PanelGroup::Tools,
  "show_adtpro_server", nullptr,
  "POM2's ADTPro server, for a real Apple II (serial cable, Ethernet or\n"
  "the cassette sockets) or for the Apple II in POM2: disk transfers with\n"
  "a folder, two VSDrive volumes, and starting ADTPro from nothing." },
{ PanelId::AiControl, "panel.aicontrol", "AI Control (HTTP)...", PanelGroup::Tools,
  "show_ai_control", nullptr,
  "Loopback HTTP control server: keys, screenshots, snapshots, reset." },

// ── Help ────────────────────────────────────────────────────────────────
// The one panel that deliberately does NOT persist: a first launch with no
// ROM opens it from the constructor, before settings are read, so a stored
// `false` would silently cancel the greeting the newcomer needs.
{ PanelId::Welcome, "panel.welcome", "Welcome / Quick Start", PanelGroup::Help,
  nullptr, nullptr,
  "Where to put ROMs/disks, keys, and signature features." },
{ PanelId::RomStatus, "panel.romstatus", "ROM Status...", PanelGroup::Help,
  "show_rom_status", nullptr,
  "Every ROM POM2 probes: present or missing, which dump resolved, and\n"
  "what breaks without it." },
{ PanelId::Abstraction, "panel.abstraction", "Abstraction Levels (LLE / HLE)...", PanelGroup::Help,
  "show_abstraction", nullptr,
  "What POM2 emulates as silicon and what it emulates as a service,\n"
  "subsystem by subsystem — plus which level is actually running (a\n"
  "missing ROM dump quietly demotes several of them) and the six\n"
  "boundaries you can move." },
};
// clang-format on

// ── The one check that makes the two halves one list ────────────────────
// Every PanelId has exactly one row, and every row names a real PanelId. A
// forgotten row, a duplicate, or a copy-pasted enumerator is a build failure
// here rather than a menu entry that toggles the wrong window.
constexpr bool panelCatalogIsComplete()
{
    if (sizeof(kPanelCatalog) / sizeof(kPanelCatalog[0]) != kPanelCount) return false;
    for (std::size_t want = 0; want < kPanelCount; ++want) {
        std::size_t seen = 0;
        for (const PanelInfo& p : kPanelCatalog)
            if (static_cast<std::size_t>(p.id) == want) ++seen;
        if (seen != 1) return false;
    }
    return true;
}
static_assert(panelCatalogIsComplete(),
              "every PanelId needs exactly one row in kPanelCatalog");

/// The row for a panel. Linear, constexpr, 56 entries — this runs at compile
/// time wherever the argument is a constant, and once per menu row otherwise.
constexpr const PanelInfo& panelInfo(PanelId id)
{
    for (const PanelInfo& p : kPanelCatalog)
        if (p.id == id) return p;
    return kPanelCatalog[0];   // unreachable: the static_assert above proved it
}

}  // namespace pom2

#endif  // POM2_PANEL_CATALOG_H
