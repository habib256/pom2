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

#ifndef POM2_MAIN_WINDOW_H
#define POM2_MAIN_WINDOW_H

// Kept lean: include only the headers of by-value members; forward-declare
// cards, panels and controllers (docs/dev/ui-mainwindow-ownership.md § MainWindow: what it owns, what its header may include).
// `M6502.h` stays because `resolveCpuMode` names the nested enum
// `M6502::CpuMode`, which cannot be forward-declared.

#include "AyTracePanel.h"
#include "FloppyBrowserCache.h"
#include "MediaDirectoryCache.h"
#include "MediaRequest.h"
#include "RomOfferText.h"   // pom2::DiskWaitingForRom member
#include "EditorMemorySnapshot.h"
#include "diskinspector/DiskInspector_ImGui.h"
#include "BrowserSessionStore.h"
#include "M6502.h"
#include "Apple2Display.h"  // HiResMode (toolbar color/mono toggle remembers submode)
#include "Mat4.h"           // pom2::OrbitCamera member (3D voxel view)
#include "AppleKeyLatch.h"
#include "HostAltKeys.h"
#include "KeyChord.h"
#include "kiosk/Kiosk.h"
#include "KeyboardJoystick.h"
#include "MousePaddleButtons.h"  // pom2::mousepaddle (issue #26)
#include "MouseGrab.h"      // pom2::mousegrab::Context (mouseGrabContext)
#include "Pom2Theme.h"      // pom2::UiAccent member (View ▸ Interface)
#include "PostScriptRender.h" // pom2::PostScriptSpooler member (LaserWriter)
#include "PrinterScreenDump.h" // pom2::ScreenDumpOptions member
#include "PanelRegistry.h"  // pom2::PanelRegistry member (the panel table)
#include "MediaPanelPaths.h"
#include "RebuiltDiskWatch.h"
#include "SlotConnectors.h" // pom2::ConnectorSection member (Slot Config)
#include "cardshortcuts/CardShortcutMenu.h" // pom2::CardShortcutPlan member (card shortcut menus)
#include "UserLayouts.h"    // pom2::layouts::State member (View ▸ Layout)
#include "RetroArtwork.h"
#include "DriveRackFilePicker.h"
#include "SessionFilePicker.h"
#include "QuickSlots.h"       // pom2::QuickSlots member (quick save / load)
#include "ConfigProfileStore.h" // pom2::ConfigProfileEntry (the profile picker)

#include "imgui.h"

#include <chrono>
#include <optional>
#include <array>
#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <map>
#include <unordered_map>
#include <memory>
#include <utility>
#include <string>
#include <vector>

struct GLFWwindow;

class Apple2Display;
class AudioSource;
class DiskIICard;
class EmulationController;
// The state-lock handle (EmulationController.h); that header stays out of here.
namespace pom2 { class StateAccess; }
namespace pom2 { class ThanksPictures; }
namespace pom2 { class MouseCoordinator; }
namespace pom2 { class PrinterCoordinator; }
namespace pom2 { class MidiOutputCoordinator; struct MidiOutByte; }
namespace pom2 { class AudioCaptureRing; class WavFileWriter; namespace aymusic { struct Capture; } }
namespace pom2 { class AudioCoordinator; }
namespace pom2 { class DevicePanelCoordinator; class SerialPanelState; }
namespace pom2 { class StorageCoordinator; }
namespace pom2 { class SlotCardFactory; }
namespace pom2 { class SlotRebuildCoordinator; }
namespace pom2 { class SlotConfigurationCoordinator; struct SessionArchive; }
namespace pom2 { class SlotProvisioningCoordinator; }
namespace pom2 { class DebugCoordinator; }
namespace pom2 { class NetworkCoordinator; }
class JoystickInput;
class ProDOSHardDiskCard;
class SuperSerialCard;

namespace pom2 {
    class AiControlServer;
    class CassetteDeck_ImGui;
    class Rewind_ImGui;
    class Disk35Controller_ImGui;
    class NtscPostProcessor;
    class CrtEffectStack;
    class Voxel3DRenderer;
    namespace crt { class Overrides; }
    class DiskController_ImGui;
    class DiskLibrary_ImGui;
    class DiskCommander_ImGui;
    class ProDOSBlockCard;
    class HdvController_ImGui;
    class JoystickPanel_ImGui;
    class LeChatMauve_ImGui;
    class Settings;
    class SmartPortCard;
    class SmartPort_ImGui;
    class PrinterSoundDevice;
    class PrinterHistory;
    class FujiNet_ImGui;
    class FloppyEmu_ImGui;
    class ImageWriter;
    class ImageWriter_ImGui;
    class Uthernet_ImGui;
    class Toolbar_ImGui;
    class CommandPalette_ImGui;
    class RomStatus_ImGui;
    class AbstractionLevels_ImGui;
    class Keyboard_ImGui;
    enum class SystemProfile;
    class MachineHold;
    enum class CharRomLocale : uint8_t;
}
namespace pom2 { class Debugger_ImGui; class MemoryHeatmap_ImGui; }
namespace pom2 { class ScreenInspector_ImGui; }
class Pom2HgrPaintHost;
class Pom2SfxHost;
namespace sfxbeep { class SfxEditor; }
class Pom2AyKeysHost; namespace pom2 { class AdtProServerPanel; struct AdtMachineLinks; }
namespace aykeys { class AyKeysEditor; }
namespace hgrpaint { class HgrPaintEditor; class PageMonitorView; } namespace textpaint { class TextEditor; }
namespace hgrsprite { class HgrSpriteEditor; }

class MainWindow
{
public:
    /// `forceIIPlus` (`--ii-plus`): load `roms/apple2.rom` even when
    /// `roms/apple2e.rom` is present, for software (e.g. Copy II Plus 8.3)
    /// that boots cleanly under the legacy ROM.
    explicit MainWindow(bool forceIIPlus = false);
    /// The machine the COMMAND LINE asked for (`--ii-plus`, `--preset`). A
    /// ROM-less start cannot apply it, so "Reload ROM" after the download
    /// must come up on it, not on the saved or default profile.
    void setLaunchProfile(pom2::SystemProfile p) { launchProfile_ = p; }
    ~MainWindow();

    /// Apply a system profile via full cold reset: stops the CPU worker,
    /// wipes RAM + soft switches, reloads ROM + char ROM, re-plugs the slot
    /// cards (mounted disk/HDV paths survive), sets the CPU type
    /// (resolveCpuMode), restarts, and persists the profile to settings.
    void applyProfile(pom2::SystemProfile p);
    pom2::SystemProfile currentProfile() const { return activeProfile; }
    bool hasSystemRom() const { return romLoaded_; }
    /// The machine is a session's: the command line's actions are not for it.
    bool sessionMachineActive() const { return sessionMachineActive_; }
    /// `path` is the disk that waits for a ROM (the user may have given it up).
    bool launchDiskWaits(const std::string& path) const { return diskWaitingForRom_.source() == path; }

    /// Out of line: an inline body would need EmulationController.h here.
    EmulationController& emul();
    Apple2Display&       displayRef();

    /// Read/write the Le Chat Mauve "Dragon Wars compatibility" toggle
    /// from main()'s Phase-B CLI handler. Returns false when no
    /// LeChatMauveCard is plugged at boot. Persisted to Settings.
    bool setChatMauveInvertBit7(bool v);
    /// `--slot N=KEY`: stage KEY (a SlotCardCatalog key, "" = empty) for
    /// slot N the way Slot Config's Apply does — settings key, save, rebuild.
    /// Refused on a machine with no physical slots and for an unknown key.
    bool setSlotCardFromCli(int slot, const std::string& key, std::string& error);
    /// `--symbols` / `--source-map` / `--break`: load the debugger's files and
    /// open its window (MainWindow_SessionFiles.cpp). UI thread, no lock.
    bool prepareDebuggerFromCli(const std::string& symbols, const std::string& sourceMap,
                                bool openPanel, std::string& error);

    void setGlfwWindow(GLFWwindow* w);

    /// Monitor content scale (`glfwGetWindowContentScale`), 1.0 on a
    /// non-HiDPI display. Set once by main() after the ctor has restored
    /// `ui_accent` / `ui_scale` from Settings; re-applies the theme so the
    /// persisted zoom lands on top of the display scale.
    void setDpiScale(float s);

    /// Host caps-lock LOCK state, latched from the GLFW modifier bits (see
    /// glfw_key_callback). Surfaced as a status-bar badge.
    void setHostCapsLock(bool on) { hostCapsLock_ = on; }

    void render();

    // Hooks installed by main.cpp into GLFW callbacks.
    void onChar(unsigned int codepoint);
    void onKey (int key, int scancode, int action, int mods);
    /// GLFW cursor-position callback. Window-relative coordinates.
    /// Routes to the Apple II Mouse Card when the cursor is inside
    /// the Apple II Screen widget; otherwise no-op (ImGui handles it).
    void onMouseMove  (double x, double y);
    void onMouseButton(int button, int action);
    /// Absolute cursor sync (mouseaw card, //c IOU mouse): drive the guest
    /// cursor to the spot under the host pointer. Called from onMouseMove
    /// and once per frame (renderScreenWindow) so a push skipped while the
    /// previous one was in flight still lands after the pointer stops.
    /// Returns true when the sync owns the motion.
    bool syncMouseAbsolute(double x, double y);
    /// GLFW window-focus callback. Releases a captured pointer when the
    /// window loses focus — a grab that survives Alt-Tab would keep
    /// swallowing the desktop's pointer with no visible owner.
    void onWindowFocus(bool focused);

    /// Host-pointer capture for the Mouse Card. `setMouseGrab(true)` puts
    /// GLFW in GLFW_CURSOR_DISABLED (unbounded relative deltas, OS cursor
    /// hidden) and takes the mouse away from ImGui; false restores both.
    /// Refused with a status message when no Mouse Card is plugged.
    /// Release: Ctrl+Alt+G, middle click, focus loss, or card unplug.
    void setMouseGrab(bool on);
    void toggleMouseGrab();

    /// Window drops are queued until visible drive targets have been drawn.
    /// A drop on a drive mounts there without rebooting; other drops and
    /// Finder opens auto-route and boot the first recognised disk image.
    void onFileDrop(int count, const char** paths, bool atPointer = false);
    void processDriveRackFileDrop();
    void restoreBrowserSession();
    /// A link or an embed: the resume store read, nothing restored, checkpoints held.
    void holdBrowserSession();
    void checkpointBrowserSession(bool running);

    // HDV helper — cold-boot through the slot-5 ProDOS block-device ROM.
    // Public for main()'s `POM2_AUTO_BOOT_HDV` (headless trace capture).
    void bootHdvImage();

    /// Play a `.pom2rec` recording of host input (File menu, a drop, the
    /// command line): its session, then its inputs (InputRecording.h).
    bool playInputRecordingFile(const std::string& path);
    /// Mount `path` into the slot matching its type (5.25" Disk II / 800K
    /// 3.5" / ProDOS HDV, via `classifyDiskForSlot`) under the active profile
    /// + slot config, then cold-boot from it. False: `errOut` has the reason.
    /// Used by the Disk Library and the CLI positional-disk / `--kiosk`
    /// launcher. UI thread only; takes the state lock internally.
    bool insertAndBootImage(const std::string& path, std::string& errOut);
    /// A disk named on the command line (or double-clicked) did not boot: say
    /// so in the window. One that waits for a ROM is named on the empty screen instead.
    void reportLaunchDiskRefusal(const std::string& path, const std::string& why);
    /// Explicit //c+ Sony mount used by --35-disk1/2; never the external
    /// SmartPort chain. UI thread only, with normal duplicate/write guards.
    bool mountOnboard35(int drive, const std::string& path, std::string& errOut);
    /// `--mount sNdM:path` (WASM-004): the image into slot `slot`, drive
    /// `drive` (0-based), through the drive rack's mount — the same checks,
    /// no boot. UI thread only.
    /// `bootDisk`: the positional disk just booted — a mount that would
    /// replace it is refused (its type may have routed it into the very
    /// drive a link also names).
    bool mountIntoDrive(int slot, int drive, const std::string& path, std::string& errOut,
                        const std::string& bootDisk = {});
#ifdef __EMSCRIPTEN__
    /// File ▸ Copy link to this setup: the profile and every mounted drive,
    /// handed to wasm/setup_link.js, which writes the link.
    void copyBrowserSetupLink();
#endif

    /// Put a diskette that has NEVER BEEN FORMATTED into the primary Disk
    /// II's `drive` (0 = drive 1, 1 = drive 2): no address fields, so an
    /// `INIT` must create them rather than overwrite them, unlike a
    /// zero-filled image, which every loader nibblizes into a formatted disk
    /// (see `DiskImage::eraseSurface`).
    ///
    /// `path` empty generates a non-colliding name under the 5.25" library
    /// folder; a caller-supplied path is refused if it already exists (it may
    /// be somebody's only copy of a game).
    /// `pathUsed` returns the backing file, where the guest's format goes.
    ///
    /// The unformatted state is NOT persistable (a .dsk cannot say "no
    /// address field here"): a session that ends before the guest formats the
    /// disk comes back with a formatted-to-zeros image. Both callers (Disk
    /// Library "New blank diskette", `--blank-disk`) tell the user so.
    /// UI thread only, like every other mount here.
    bool insertBlankDiskette(int drive, const std::string& path,
                             std::string& pathUsed, std::string& errOut);

    /// A new FORMATTED, empty data disk into drive `drive` of the Disk II:
    /// `format` 1 = DOS 3.3 (a .dsk), 2 = ProDOS (a .po, volume /BLANK).
    /// The file gets a generated name in the library folder, is created
    /// exclusively (never over a disk the user owns), and is then mounted
    /// like any other image — unlike the unformatted one, this state IS the
    /// file's, so it persists. No operating system is on it (DiskBuilder.h).
    bool insertFormattedDiskette(int drive, int format,
                                 std::string& pathUsed, std::string& errOut);

    /// Write everything the next launch needs into the settings store and
    /// commit it (MainWindow_Session.cpp). Called from the destructor on the
    /// desktop; the browser build's main() never returns, so its frame-loop
    /// heartbeat and page lifecycle events call it. Idempotent, and a no-op
    /// on disk when nothing changed since the last call.
    ///
    /// `flushMedia` runs the media flush first (the browser heartbeat wants
    /// it). The desktop quit passes false: `~MainWindow` has just flushed
    /// under the lock.
    void persistSession(bool flushMedia = true, bool publishSettings = true);
    /// The quit's saves, inside Windows' WM_ENDSESSION (SessionEndHost.h): the
    /// process may be killed as soon as it returns. Media and settings first.
    /// Destroys nothing; the destructor may still follow. Draw no frame after it.
    void saveForSessionEnd();
    /// The rest of them, slower or less precious: audio, MIDI, the printer.
    void saveTakesForSessionEnd();
    bool savedForSessionEnd() const { return savedForSessionEnd_; }
    void restoreConfigProfileSpeed();
    void noteCliSpeedOverride(int budget) { cliSpeedBudget_ = budget; }   ///< persistSession has why
    void watchRebuiltDisksForThisRun() { rebuiltDiskForced_ = true; }   ///< --watch-disks
    void renderRebuiltDiskMenuItem();
    void pollRebuiltDisks();         ///< each frame: RebuiltDiskWatch.h
    void restartOnNewestDisks();     ///< the toolbar's Restart
    bool restartProgram(const std::vector<pom2::MountedImageLocation>& rebuilt);
    void persistMediaDiversions();   ///< each frame: keys follow a diverted disk

    /// Build and mount a ProDOS /HOST/ volume from `path` (guest writes go
    /// back to the folder) on an HDV card, auto-provisioning the card when
    /// necessary. Does not boot it: the synthetic volume deliberately has no
    /// boot blocks. `bay` 0 = drive 1, 1 = drive 2 (beside a boot HDV
    /// already in drive 1).
    bool mountProDOSFolder(const std::string& path, std::string& errOut,
                           int bay = 0);

    /// Start the loopback automation endpoint explicitly for this process.
    bool startAiControlFromCli(unsigned short port, std::string& errOut);

    /// CLI (`--fujinet` / `--fujinet-serial`): plug a FujiNet relay card into
    /// `slot` and arm its link before the machine boots, so an autostart scan
    /// finds a FujiNet on its first pass. `serialDevice` empty in serial mode
    /// means "auto-pick when exactly one candidate exists".
    ///
    /// `slot` is IN/OUT. When `slotExplicit` is false it is a preference: if
    /// taken (slot 7 defaults to the Le Chat Mauve), POM2 takes the first free
    /// slot (7→1) and writes it back. An EXPLICIT `--fujinet-slot N` that is
    /// occupied is an error: destroying a live card would race the CPU worker,
    /// and the user's card is never silently evicted.
    ///
    /// The request is REMEMBERED so `plugSlotsFromSettings()` re-applies it
    /// after every slot rebuild (a `--preset` on the same command line does
    /// one): a one-shot CLI card never writes its `slot_N_card` key.
    bool plugFujiNetFromCli(int& slot, bool slotExplicit, bool serial,
                            const std::string& serialDevice,
                            int tcpPort, std::string& errOut);

    /// Remember a `--fujinet` request WITHOUT plugging it on the live bus:
    /// `--preset` rebuilds it from settings, and the live machine may be a
    /// //c that cannot take the card (plugFujiNetFromCli would refuse).
    void rememberCliFujiNet(int slot, bool slotExplicit, bool serial,
                            const std::string& serialDevice, int tcpPort);
    /// `--slot N=KEY` overrides still to come: a taken slot is not final yet.
    void setCliSlotOverridesPending(bool p) { cliSlotOverridesPending_ = p; }

#ifdef __EMSCRIPTEN__
    /// Browser UX: toolbar reset should relaunch the boot image that was
    /// passed in through the WASM page arguments (Total Replay by default).
    void setBrowserResetBootImage(const std::string& path) { browserResetBootImage_ = path; }
#endif

    /// Startup only. A --kiosk launch keeps state.cfg read-only even after
    /// switching back to the windowed desktop.
    void setKioskMode(bool k);
    bool kioskMode() const { return kiosk_.active(); }
    bool settingsReadOnly() const { return kiosk_.settingsReadOnly(); }

    /// Runtime GUI ↔ kiosk transition: flips the flag AND moves the GLFW
    /// window between exclusive full-screen and its previous windowed
    /// geometry. Kiosk is only a windowing + render-path +
    /// settings-write-suppression mode: the emulated machine is NOT touched.
    /// With no window bound (headless tests) it only flips the flag.
    /// Returns the new state.
    bool toggleKioskMode();
    /// Explicit form of the above.
    void setKioskModeRuntime(bool k);

private:
    // Owning members are unique_ptr to forward-declared types; the ctor / dtor
    // are out of line because unique_ptr<T> destruction needs T complete.
    std::unique_ptr<EmulationController>          controller;
    std::unique_ptr<Apple2Display>                display;
    // Toolbar color↔mono toggle: the last submode used on each side.
    Apple2Display::HiResMode lastColorHiResMode_ = Apple2Display::HiResMode::ColorNTSC;
    Apple2Display::HiResMode lastMonoHiResMode_  = Apple2Display::HiResMode::MonoWhite;
    /// Owns the memory viewer and its two-phase contract: the snapshot is
    /// read under the machine lock, staged edits are flushed after it is
    /// released. Flushing inline would self-deadlock — the write sink
    /// re-takes the same non-recursive mutex.
    std::unique_ptr<pom2::DebugCoordinator>       debugCoordinator_;
    /// Run-control debugger panel; its state and decisions live in Debugger_ImGui.
    std::unique_ptr<pom2::Debugger_ImGui>        debuggerPanel;
    std::unique_ptr<pom2::ScreenInspector_ImGui> screenInspector_;
    std::unique_ptr<pom2::MemoryHeatmap_ImGui>   memHeatmap_;
    int screenRenderedFrame_ = -1;   ///< ImGui frame of the last display render
    std::unique_ptr<pom2::Settings>               settings;
    std::unique_ptr<pom2::CassetteDeck_ImGui>     cassetteDeck;
    std::unique_ptr<pom2::Rewind_ImGui>           rewindPanel_;
    // One panel per Disk II card, in diskIICards() order. diskPanel is the
    // primary (lowest-slot) panel used by the legacy menu.
    std::vector<std::unique_ptr<pom2::DiskController_ImGui>> diskPanels;
    pom2::DiskController_ImGui*                              diskPanel = nullptr;
    std::unique_ptr<pom2::Disk35Controller_ImGui> disk35Panel;
    std::unique_ptr<pom2::DiskLibrary_ImGui>      diskLibrary;
    std::unique_ptr<pom2::DiskCommander_ImGui>    diskCommander_;
    std::unique_ptr<pom2::MachineHold> diskSwapHold_;
    pom2::SystemProfile diskSwapProfile_{};
    bool diskSwapRestoreGrab_ = false;
    // Ctrl+Shift+P opens the command palette.
    std::unique_ptr<pom2::CommandPalette_ImGui>   cmdPalette;
    std::unique_ptr<pom2::HdvController_ImGui>    hdvPanel;
    std::unique_ptr<pom2::SmartPort_ImGui>        smartPortPanel;
    std::unique_ptr<pom2::FujiNet_ImGui>          fujiNetPanel;
    // BMOW Floppy Emu: the device model (mode/SD/favorites) + its OLED panel.
    std::unique_ptr<pom2::FloppyEmuDevice>        floppyEmu;
    std::unique_ptr<pom2::FloppyEmu_ImGui>        floppyEmuPanel;
    std::unique_ptr<pom2::JoystickPanel_ImGui>    joystickPanel;
    // Apple ImageWriter II: the host-side printer (page raster +
    // control-language interpreter) and its paper-tray window.
    // `PrinterCoordinator` streams the plugged interface card's spool into it.
    /// Declared BEFORE imageWriter: the ctor initialiser list runs in
    /// declaration order, and imageWriter is handed this pointer there.
    std::unique_ptr<pom2::PrinterSoundDevice>     printerSound;
    /// Durable printouts. Every ejected sheet is written here, so a printout
    /// outlives the session — the in-ImageWriter stack is capped at 32 and
    /// dies with the process.
    std::unique_ptr<pom2::PrinterHistory>         printerHistory;
    std::unique_ptr<pom2::ImageWriter>            imageWriter;
    std::unique_ptr<pom2::ImageWriter_ImGui>      imageWriterPanel;
    std::unique_ptr<pom2::LeChatMauve_ImGui>      chatMauvePanel;
    std::unique_ptr<pom2::Toolbar_ImGui>          toolbar;
    // Portable HGR Paint editor (src/hgrpaint/, shared verbatim with POM1)
    // + its POM2 host seam (pokes / offscreen NTSC render / file I/O).
    std::unique_ptr<Pom2HgrPaintHost>             hgrPaintHost;
    std::unique_ptr<hgrpaint::HgrPaintEditor>     hgrPaintEditor;
    std::unique_ptr<hgrpaint::PageMonitorView>    pageMonitor_;   // lazy: pageMonitorView()
    std::unique_ptr<textpaint::TextEditor>        textEditor_;    // Tools > Text Editor (MainWindow_TextEditor.cpp)
    /// Tools > Speaker SFX editor: POM1's beeper editor (src/sfxbeep/) and
    /// POM2's host for it (Pom2SfxHost.h). MainWindow_Thanks.cpp draws it.
    std::unique_ptr<Pom2SfxHost>                  sfxHost_;
    std::unique_ptr<sfxbeep::SfxEditor>           sfxEditor_;
    bool showSfxEditor_ = false;
    void renderSfxEditorWindow();
    // Sprite editor (src/hgrsprite/) — reuses the same host seam.
    std::unique_ptr<hgrsprite::HgrSpriteEditor>   hgrSpriteEditor;
    /// Tools > AY Keyboard: an AY-3-8910 piano and PT3 / VGM / YM player on
    /// private chips (src/aykeys/) and POM2's host for it (Pom2AyKeysHost.h).
    /// MainWindow_AyKeys.cpp draws it and routes dropped tunes to it.
    std::unique_ptr<Pom2AyKeysHost>               ayKeysHost_;
    std::unique_ptr<aykeys::AyKeysEditor>         ayKeysEditor_;
    void renderAyKeysWindow();
    std::unique_ptr<pom2::AdtProServerPanel> adtProServer_; void renderAdtProServerWindow(); void tickAdtProServer(); bool routeAdtProDrop(int count, const char** paths, bool atPointer); std::shared_ptr<pom2::AdtMachineLinks> adtMachineLinks_; void stopAdtMachineLinks();   // Tools ▸ ADTPro Server (MainWindow_AdtPro.cpp), built on first use; takes a volume dropped on it; the emulated machine's Ethernet / cassette servers, stopped before the machine is replaced
    bool routeAyTuneDrop(int count, const char** paths);
    bool routePaintFontDrop(int count, const char** paths, bool atPointer);   // a font file: the Paint editor's Text tool

    // ── Coordinators ─────────────────────────────────────────────────────
    // No `*Card` pointer is cached here: a slot rebuild or profile switch
    // destroys the cards, GLFW callbacks hold no lock, and the CPU thread
    // writes card state (printer spools). The coordinators re-resolve cards
    // from the live SlotBus on every use, and read or change their STATE under
    // lockState(). Several instances of a kind can coexist (the //c has TWO
    // SSC-compatible ports; "mockingboard" and "mockingboard_c" are distinct
    // keys to the single-instance rule): enumerate, never assume one.

    /// Host-mouse boundary: resolves both mouse implementations from the
    /// live SlotBus under the machine lock and publishes immutable inspector
    /// snapshots. Owns no card pointer.
    std::unique_ptr<pom2::MouseCoordinator> mouseCoordinator_;

    /// Host network policy: resolves the FujiNet card (which owns a listening
    /// socket or open serial device, and a worker thread) under the machine
    /// lock for every panel frame, and owns the host-only state that has no
    /// emulated counterpart — the serial scan, the helper paths, the status
    /// line.
    std::unique_ptr<pom2::NetworkCoordinator> networkCoordinator_;

    /// Host printer cable: resolves every feed source under lockState(),
    /// drains exactly one by physical priority and hands an owned byte
    /// batch out after unlocking. Owns no card pointer.
    std::unique_ptr<pom2::PrinterCoordinator> printerCoordinator_;
    // The Passport MIDI card's host side (MainWindow_Midi.cpp).
    std::unique_ptr<pom2::MidiOutputCoordinator> midiOut_;
    std::vector<pom2::MidiOutByte> midiBytes_;
    std::vector<std::string> midiPorts_;
    bool midiPortsListed_ = false;
    std::string midiRecordStatus_;
    std::string soundFolder_;
    std::string soundImportStatus_;
    int mockingboardPanelSlot_ = -1;
    int phasorAy_ = 0;
    int phasorCompareAy_ = 4;
    // AUDIO-013 (MainWindow_Recording.cpp): the Mockingboard whose AY
    // writes are being recorded (by slot, never by pointer — a profile
    // switch can replace the card), and the mixed-bus WAV take.
    pom2::AyTracePanel ayTracePanel_;
    int ayCaptureSlot_ = 0; std::unique_ptr<pom2::aymusic::Capture> ayTake_;   // …stopped, not saved yet
    void saveAyTake(bool vgm);
    std::unique_ptr<pom2::AudioCaptureRing> wavRing_;
    std::unique_ptr<pom2::WavFileWriter> wavWriter_;
    std::string recordStatus_;
    /// PostScript jobs for the LaserWriter head, rendered off the UI thread
    /// by an external interpreter (PostScriptRender.h). Owned here because
    /// the pump that feeds it lives here; it never touches `stateMutex`.
    pom2::PostScriptSpooler postScriptSpooler_;
    /// A serial line has no end-of-file: kPostScriptIdleFlush machine seconds
    /// (host time would let a pause cut a job in two) without
    /// a PostScript byte end the job, so a driver that just stops gets a page.
    double postScriptIdle_ = 0.0;   // the machine second of the last byte
    static constexpr double kPostScriptIdleFlush = 1.5;

    /// Audio bus policy: owns the authoritative registration inventory used
    /// for teardown, and resolves every Mockingboard / Phasor / Echo variant
    /// from the live SlotBus for the mixer and the inspectors.
    std::unique_ptr<pom2::AudioCoordinator> audioCoordinator_;

    /// Chat Mauve, Clock, Uthernet I/II and the Super Serial inventory:
    /// resolves each from the live SlotBus, copies an immutable snapshot for
    /// ImGui and applies the frame's commands after re-resolution.
    std::unique_ptr<pom2::DevicePanelCoordinator> devicePanelCoordinator_;

    /// Storage policy: discovers the slot-sorted Disk II / HDV / CFFA /
    /// SmartPort topology on demand, owns the preferred-block-device rule and
    /// routes every mount / eject / write-back / conversion under the machine
    /// lock, persisting settings only after unlocking.
    std::unique_ptr<pom2::StorageCoordinator> storageCoordinator_;

    /// Slot-card construction: resource lookup, ROM validation and the
    /// Mouse implementation fallback for the keys it owns. MainWindow keeps
    /// the runtime wiring (CPU pointer, sound sinks, IWM) and SlotBus
    /// ownership — composition, not construction.
    std::unique_ptr<pom2::SlotCardFactory> slotCardFactory_;

    /// The slot-rebuild transaction: stable → prepared → rebuilding →
    /// stable. Only a successful media flush may prepare it, and it owns the
    /// order in which consumers detach before SlotBus is cleared.
    std::unique_ptr<pom2::SlotRebuildCoordinator> slotRebuildCoordinator_;

    /// The three slot maps kept apart: the effective plan resolved from
    /// settings + profile, the staged Slot Config draft, and an immutable
    /// snapshot copied from the live SlotBus.
    std::unique_ptr<pom2::SlotConfigurationCoordinator> slotConfigCoordinator_;

    /// Session-only boot provisioning: the HDV/SmartPort preference order,
    /// the //c-class rule, free-slot choice and the non-persistent marking,
    /// shared by the CLI, drag-and-drop and Floppy Emu paths.
    std::unique_ptr<pom2::SlotProvisioningCoordinator> slotProvisioningCoordinator_;

    // Ethernet: the panel and settings track one Uthernet I and one II,
    // although both are multi-pluggable in principle (each extra NIC on the
    // virtual network would need its own MAC).
    /// Status of the Mouse Card ROM probe, shown by Slot Configuration.
    /// "" = not yet probed, "loaded: <paths>" = ready, otherwise the
    /// failure message.
    std::string                  mouseRomStatus;

    /// Canonical per-slot card keys (SlotCardCatalog; "" = empty), as
    /// resolved by `plugSlotsFromSettings()` and persisted on shutdown.
    /// Index 0 is the language-card slot and is always empty here.
    std::array<std::string, 8> slotCards{};

    std::unique_ptr<JoystickInput> joystick;
    GLFWwindow*                    window = nullptr;

    unsigned int screenTexture = 0;     // GL texture name (lazy)
    int          screenTextureWidth  = 0;
    int          screenTextureHeight = 0;
    // OpenEmulator-style composite NTSC shader pipeline. Initialised on the
    // first ColorCompositeOE frame, then kept alive across mode toggles so
    // the persistence state survives.
    std::unique_ptr<pom2::NtscPostProcessor> ntscFx;
    // The glass settings PER MONITOR (CrtPresets.h): a built-in preset for
    // each display mode plus the fields the user changed on it. `ntscFx`'s
    // parameters are always the resolution of `crtMonitor_` — never written
    // directly, or the next change of display mode would lose the edit.
    std::unique_ptr<pom2::crt::Overrides> crtOverrides_;
    int crtMonitor_ = -1;               ///< pom2::crt::Monitor behind ntscFx's params
    void loadCrtSettings();             ///< MainWindow_CrtPanel.cpp
    void saveCrtSettings();
    void syncCrtMonitor();              ///< follow the display mode; cheap, every frame
    // Universal CRT effect stack: the scanline / shadow-mask / barrel /
    // persistence / BCS layers on the framebuffer of ANY colour mode, with
    // the NtscParams of the CRT Settings panel. Switched by
    // `crtEffectsEnabled`; when on, always runs for non-OE
    // pipelines (OE bakes its own effects in its demod shader). Lazily
    // initialised.
    std::unique_ptr<pom2::CrtEffectStack> crtFx;
    // 3D voxel view (MicroM8 "Voxel Cube"): the presented framebuffer as an
    // upright 4:3 slab of equal-depth instanced cubes under an orbit camera
    // (left-drag / wheel). Works on any HiResMode. Lazily initialised.
    std::unique_ptr<pom2::Voxel3DRenderer> voxel3d_;
    pom2::OrbitCamera voxelCam_;
    // Master switch of the CRT glass (CRT Settings window). Off: the colour
    // demod still runs, the raw framebuffer is presented. Persisted as
    // `crt_effects_enabled`.
    bool         crtEffectsEnabled = true;
    bool         monitorArtworkEnabled = true;
    pom2::RetroArtwork retroArtwork_;
    pom2::DriveRackFilePicker driveRackFilePicker_;
    pom2::SessionFilePicker sessionFilePicker_;
    pom2::QuickSlots quickSlots_;   // runQuickSlot (MainWindow_SessionFiles.cpp)
    bool suppressNextHostChar_ = false;   // host repeat or quick-slot chord
    std::vector<pom2::DriveRackHit> driveRackHits_;
    int driveRackHitFrame_ = -1;
    pom2::SystemProfile driveRackPickerProfile_{};
#ifdef __EMSCRIPTEN__
    bool browserDiskTargetsDrive_ = false;
    pom2::DrivePicture browserDiskTarget_;
    pom2::SystemProfile browserDiskProfile_{};
    void chooseBrowserDisk(const pom2::DrivePicture* target = nullptr);
#endif
    std::vector<std::string> driveRackPendingDrop_;
    ImVec2 driveRackDropPosition_{};

    // Presentation aspect. The Apple II's 280×192 active area was shown on a
    // 4:3 CRT → its pixels are NOT square.
    //   Square   — 1:1 logical pixels (the crisp emulator default)
    //   Crt43    — the raster's 4:3 monitor shape
    //   Integer  — Square snapped to an integer multiple (no scaling shimmer)
    //   Measured — the window a correctly adjusted monitor shows, which is
    //              none of the other three. [B] Sather, *Understanding the
    //              Apple II* ch. 8 COMPUTES it from line/field timing (no
    //              ruler): 1.225:1 on NTSC; [F] ~1.507 on PAL is POM2's own
    //              derivation by the same method (CpuClock.h). The Apple fills only part of the
    //              raster. See `measuredWindowAspect` (CpuClock.h) for the
    //              derivation and the switch in `MainWindow_Screen.cpp`.
    enum class AspectMode { Square, Crt43, Integer, Measured };
    AspectMode   aspectMode = AspectMode::Square;

    // ── Docking layout (View ▸ Layout) ───────────────────────────────────
    // ImGui persists the viewport DockSpace in imgui.ini. Presets name
    // windows by title. applyDockLayout puts unlisted panels in the side group.
    enum class DockLayout {
        Reset,        ///< "Mini-Apple II": screen over the keyboard; Drives, Disk Library, Slot Configuration tabbed right.
        Emulation,    ///< Screen wide, storage panels right. No debug tools.
        Debug,        ///< "Basic Dev": screen left, Debugger right, Watch under it.
        Basic,        ///< The built-in Basic profiles, first launch only: screen, Drives over Disk Library.
    };
    ImGuiID    dockspaceId_        = 0;
    DockLayout pendingDockLayout_  = DockLayout::Reset;
    bool       dockLayoutRequested_= false;
    /// A layout has been seeded into `imgui.ini` (persisted as
    /// `ui_dock_seeded`): later launches keep what the user docked.
    bool       dockSeeded_         = false;
    bool       focusDefaultDrives_ = false;
    // "Previous layout" + personal layouts (MainWindow_Layouts.cpp, policy
    // in UserLayouts.h): every chosen layout first keeps what was on screen.
    pom2::layouts::State layouts_;
    void requestDockLayout(DockLayout preset);   ///< menu + palette: keep, then queue
    pom2::layouts::Snapshot captureLayout();
    void applyLayoutSnapshot(const pom2::layouts::Snapshot& s);
    void startLayouts();
    void layoutMenuRows();                        ///< View ▸ Layout, below the presets
    bool runLayoutCommand(const std::string& id); ///< false = not a layout id
    void forEachLayoutCommand(const std::function<void(const std::string& id,
                              const std::string& label, bool enabled)>& add);
    void renderLayoutDialogs();
    // ── Disk Library favourites / recents ────────────────────────────────
    // SettingsList packs these paths into the library_favourites and
    // library_recents settings.
    std::vector<std::string> libraryFavourites_;
    std::vector<std::string> libraryRecents_;
    static constexpr std::size_t kMaxLibraryRecents = 12;
    /// Move `path` to the front of the recents list, de-duplicating and
    /// trimming to kMaxLibraryRecents.
    void noteLibraryRecent(const std::string& path);

    void renderDockSpace();
    /// Build the command list, draw the palette, dispatch the pick.
    void renderCommandPalette();
    void openShortcutHelp();
    void renderShortcutHelp();
    void renderConfigProfileDialog();
    bool saveConfigProfile(const std::string& name, bool replace, std::string& error, bool& exists);
    bool configProfileRequested_ = false, configProfileOpenRequested_ = false, configProfilePickBasic_ = false;
    char configProfileName_[49] = {};
    std::string configProfileError_;
    std::vector<pom2::ConfigProfileEntry> configProfileEntries_;
    std::optional<std::string> configProfileRestart_;
    bool shortcutHelpRequested_ = false;
    std::string shortcutHelpPanel_;

    // ── Panels ───────────────────────────────────────────────────────────
    // One table (PanelCatalog.h: title, menu, settings key, default, tooltip)
    // + one binding list (MainWindow_Panels.cpp); the menus, palette, palette
    // dispatch and settings round-trip all derive from them.
    /// A panel's visibility, stored in `PanelRegistry`.
    bool& show(pom2::PanelId id) { return panels_.visible(id); }
    bool  show(pom2::PanelId id) const { return panels_.visible(id); }

    /// Attach every panel's runtime bits — availability, dynamic label, and
    /// how it draws. Called once, before settings are read.
    void registerPanels();
    /// Attach each panel's draw call.
    void registerPanelDraws();
    /// One menu row for `id`: label (dynamic when the panel carries a slot),
    /// shortcut, tooltip, greyed when its card is not plugged.
    void panelMenuItem(pom2::PanelId id, const char* menuLabel = nullptr);
    /// Draw every visible panel.
    void renderPanels(float deltaSeconds);
    /// Every panel of one menu group, in catalog order.
    void panelMenuGroup(pom2::PanelGroup group);
    /// Feed every panel to the command palette. A callback, so that
    /// CommandPalette_ImGui stays forward-declared here.
    void forEachPanelCommand(
        const std::function<void(const char* id, const std::string& label,
                                 const char* shortcut, bool enabled,
                                 bool checked)>& add) const;
    /// Toggle a "panel.*" command. False = not a panel id, keep looking.
    bool runPanelCommand(const std::string& id);
    void loadPanelVisibility();
    void savePanelVisibility();
    /// Close every panel (the browser build's chrome-light startup).
    void hideAllPanels();

    pom2::PanelRegistry panels_;
    /// Frame delta handed to the two panels that pace themselves (cassette,
    /// rewind). Set by renderPanels() immediately before the draw loop.
    float panelDelta_ = 0.0f;
    /// Execute a palette command by id: the single dispatch point.
    void runCommand(const std::string& id);
    /// Open the palette (Ctrl+Shift+P, or Tools ▸ Command palette).
    void openCommandPalette();
    void applyDockLayout(DockLayout preset);
    void selectDebugTabs();
    /// Power-on, deferred to the window's first quiet frames (MainWindow.cpp
    /// § "The machine starts once the window can keep up with it").
    void powerOnWhenReady();
    bool powerOnPending_ = false;
    int  powerOnFrames_ = 0, powerOnQuietFrames_ = 0;
public:
    /// Start the machine now if it has not started yet. main.cpp calls it
    /// before running command-line actions that drive the machine.
    void powerOnNow();
    /// main.cpp, between two frames (before ImGui::NewFrame): the one point
    /// where the style and a restored layout can safely be replaced.
    void beforeNewFrame();
private:
    /// The layout about to be applied was CHOSEN (menu, palette) and not
    /// applied by POM2 itself on a first run: only a chosen layout opens
    /// and closes panels. See applyDockLayout.
    bool dockLayoutByUser_ = false;
    /// The Slot Configuration panel was open when a slotless profile closed
    /// it: a profile with slots opens it again (applyProfileTransaction).
    bool slotConfigHiddenByProfile_ = false;
    int  slotConfigQuietFrames_ = 0;   ///< frames its window appears without taking the focus
    int  debugTabsFrames_ = 0;   ///< frames left to front the Debug layout's tabs
    bool miniSizeAsked_ = false;     ///< Mini-Apple II: the window resize was requested (once)
    bool debugTabsInspector_ = true; ///< also hand the focus to the Screen Inspector (Debug preset)

    // ── Interface appearance (View ▸ Interface) ──────────────────────────
    // Accent hue + user zoom, both persisted (`ui_accent` / `ui_scale`).
    // Effective geometry scale = uiScale_ × dpiScale_ (setDpiScale). Changes
    // rebuild the style from scratch before the next frame: ScaleAllSizes is
    // cumulative and would compound (see Pom2Theme.h).
    pom2::UiAccent uiAccent_ = pom2::UiAccent::Amber;
    float          uiScale_  = 1.0f;
    float          dpiScale_ = 1.0f;
    bool           uiThemePending_ = false;
    void loadAppearanceSettings();
    void renderAppearanceMenu();
    void setUiScale(float scale);
    void stepUiScale(int direction);
    void applyUiTheme();

    // Host caps-lock state (status-bar badge). Latched from GLFW modifier
    // bits, so unknown (no badge) until the first key press. Acceptable: the
    // badge explains unexpected uppercase, which requires typing.
    bool hostCapsLock_ = false;
    pom2::EditorMemorySnapshot editorMemory_;
    bool         rewindHeldPrev_  = false;   // hold-to-rewind edge tracker (F6 + toolbar)
    // Uthernet I / II status, host transport, W5100 socket table: one window,
    // tabbed between whichever cards are in.
    std::unique_ptr<pom2::Uthernet_ImGui> ethernetPanel;
    /// Whether the printer's full input buffer holds the ACK line and so
    /// blocks the guest — the real handshake. OFF by default: faithful, but
    /// an emulator that stops responding for two minutes (a Print Shop card)
    /// reads as a crash, and the printout builds up at the same speed either
    /// way. Opt in from the ImageWriter panel.
    bool         printerBackPressure = false;
    // "Save spool as…" path: a timestamped name under the per-user printouts
    // on first open, then reused within the session.
    std::string  printerSavePath;
    // Last save outcome, shown under the Save button. Empty = nothing saved.
    std::string  printerLastSaveStatus;
    // Mouse Inspector CSV log path. Empty = not logging. The stream is
    // flushed after every row so a crash still leaves a usable trace.
    std::string  mouseInspectorLogPath;
    std::unique_ptr<std::ofstream> mouseInspectorLogStream;
    double       mouseInspectorLastLogTime = 0.0;
    // ROM Status: every dump POM2 probes, present/missing, with what breaks
    // without it — the first place to look when a profile boots the wrong
    // firmware or a card won't plug.
    std::unique_ptr<pom2::RomStatus_ImGui> romStatusPanel;
    // Abstraction Levels: which subsystems run as silicon (LLE) or as a
    // service (HLE), which level is running RIGHT NOW (a missing dump degrades
    // several of them silently), and the four boundaries the user can move.
    // Companion to docs/lle_vs_hle.md.
    std::unique_ptr<pom2::AbstractionLevels_ImGui> abstractionPanel;
    // BMOW Floppy Emu panel: the Favorites-vs-File-Explorer toggle, and the
    // last mount/eject/mode message shown under the OLED.
    bool         floppyEmuFavActive_ = false;
    std::string  floppyEmuStatus;
    std::unique_ptr<pom2::SerialPanelState> serialPanel_;

    // ── AI Control server (HTTP/1.1 on 127.0.0.1) ────────────────────────
    // attach()'d after EmulationController is wired, start()'d if the
    // persisted setting was on at last shutdown.
    std::unique_ptr<pom2::AiControlServer> aiServer;
    // Set in the constructor body from AiControlServer::kDefaultPort.
    int          aiPortInput   = 0;
    std::string  aiTokenInput;
    /// `$POM2_AI_CONTROL_TOKEN` when `--ai-control` used it. It outranks the
    /// panel's field, which then shows that instead of offering an edit that
    /// would silently replace the secret.
    std::string  aiEnvToken_;
    /// True when the ONLY thing that started the AI server this session was
    /// `--ai-control`. A boot flag is a per-run request, not a saved opt-in;
    /// see persistSession.
    bool         aiControlFromCliOnly_ = false;

    // Auto-turbo while the Disk II motor is spinning: ~60 MHz emulated for
    // the read turns a real Apple II's 10-15 s boot at 1 MHz into <1 s. Off by
    // default: it loses the authentic speed, and collapsing wall-clock time
    // mutes the seek/spindle sounds.
    bool        diskTurboWhileMotor = false;
    bool        diskTurboActive = false;

    // ProDOS hard disk / HDV state. The default mounted image is whatever
    // the constructor finds first under hdv/ (alphabetical) — no auto-boot.
    // Mount-dialog state lives in `hdvPanel`.
    std::string hdvPath;
    std::string hdvStatus;
    /// Threshold / inversion for Machine ▸ Print screen. Auto-invert by
    /// default, so a text screen prints black-on-white instead of flooding
    /// the sheet.
    pom2::ScreenDumpOptions printerDumpOptions_;
    /// How many sheets the printer had ejected when the archiver last ran.
    /// Compared against ImageWriter's MONOTONIC eject counter: the page stack
    /// is capped at 32 and can drop pages between two frames.
    uint64_t printerArchivedSheets_ = 0;
    std::optional<std::chrono::steady_clock::time_point> printerArchiveRetry_;

    std::string tapeStatusMessage;
    double      tapeStatusUntil = 0.0;
    double      lastFrameTime   = 0.0;
    pom2::RebuiltDiskWatch rebuiltDisks_;
    double      rebuiltDiskNextPoll_ = 0.0;
    bool        rebuiltDiskForced_ = false;   ///< --watch-disks: this run only
    double      diskRefusalShownAt_ = 0.0;   ///< when the refusal dialog appeared (Enter waits)
    int         pendingFujiNetBootSlot_ = 0;
    uint32_t    pendingFujiNetBootGeneration_ = 0;
    double      pendingFujiNetBootUntil_ = 0.0;

    // Paste-from-file dialog state.
    bool        showPasteFileDialog = false;
    std::string pasteDialogPath;
    bool        pasteAutoUppercase  = false;

    // ── Keyboard policy state (MainWindow_Input.cpp / KeyChord.h) ───────
    /// Host Left / Right Alt → Open- / Solid-Apple (HostAltKeys.h); also
    /// `rightAltDown()` for the AltGr tests, `mods` folding both Alts.
    pom2::hostalt::HostAltKeys hostAlt_;
    /// Its levels into `appleKeys_`' host half, pushed only on a change.
    void applyHostAlt(const pom2::hostalt::HostAltKeys::Levels& levels);
    pom2::KeyboardJoystick keyboardJoystick_;
    bool inputWindowFocused_ = true;
    bool keyboardJoystickAllowed() const;
    /// INPUT-003: `paddle_mouse` (default off) and `paddle_mouse_range`
    /// (percent of the screen that sweeps 0..255, default 100). PaddleMouse.h.
    bool   paddleMouseEnabled() const;
    double paddleMouseRange() const;
    /// Issue #26: the host mouse buttons as PB0-PB2 — `mouse_paddle_buttons`
    /// (off | auto | on, default auto) and `mouse_paddle_button_pb0..2`
    /// (none | left | right | middle). Policy in MousePaddleButtons.h.
    pom2::mousepaddle::Mode    mousePaddleButtonsMode() const;
    pom2::mousepaddle::Mapping mousePaddleButtonsMapping() const;
    void setMousePaddleButtonsMode(pom2::mousepaddle::Mode mode);
    void setMousePaddleButtonMapping(int pbIdx, int hostButton);
    /// The Machine-menu entry; the Joystick panel carries the same controls.
    void renderMousePaddleButtonsMenu();
    pom2::mousepaddle::Tracker mousePaddleTracker_;
    /// The facts the last poll decided with — the menu and the Joystick
    /// panel show the same verdict (`inactiveReason`) without re-deriving it.
    pom2::mousepaddle::Context mousePaddleLastCtx_;
    /// The previous frame's `screenHovered_`. The live flag is cleared BEFORE
    /// the game-port poll and set again AFTER it (renderScreenWindow), so the
    /// poll must read this copy: `screenHovered_` is always false there, and
    /// INPUT-003's left/right = PB0/PB1 would never press.
    bool screenHoveredLastFrame_ = false, screenPressHeld_ = false;   // …and a left press that began on it
    /// Host Shift keys held, OR'd onto the //e Shift-key mod's PB2 wire.
    bool        leftShiftDown_  = false;
    bool        rightShiftDown_ = false;
    bool        leftCtrlDown_   = false;   // the ][+ Ctrl wire (PADDL3 / SW1)
    uint64_t    hostLevelsSeen_ = 0;       // EmulationController::hostLevelsReleased
    bool        rightCtrlDown_  = false;
    /// `keyboard_alt_apple_keys` (default on): Left/Right Alt drive
    /// Open/Solid Apple, i.e. the PB0/PB1 fire buttons. Off is the escape
    /// hatch for layouts where Alt/Option is how ordinary characters are
    /// typed (macOS French: { } [ ] |). Read lazily from Settings on the
    /// first Alt event so no constructor ordering is involved.
    mutable bool altAppleKeysEnabled_  = true;
    mutable bool altAppleKeysLoaded_   = false;
    /// The setting above, loaded on first use.
    bool altAppleKeysSetting() const;
    /// Change it from the UI: persisted, and a host Alt latch that was down
    /// is released (it would otherwise stay pressed for good).
    void setAltAppleKeysSetting(bool on);

    // Slot number of the DiskII the Insert-disk popup currently routes to.
    // Latched when any panel sets `insertDialogOpen`, cleared when the popup
    // closes, so the popup survives a profile switch replacing the panels.
    int         diskDialogTargetSlot = -1;

    // Boot-time ROM probing.
    std::string romPath = "roms/apple2.rom";
    std::string charRomPath = "roms/apple2_char.rom";
    std::string romStatus = "no ROM loaded";

    // User-selected character-generator ROM locale, persisted as
    // `char_rom_locale`. ProfileDefault = the active profile's
    // charRomProbeOrder; anything else bypasses the probe. Initialised in the
    // constructor (a forward-declared enum can't be initialised inline).
    pom2::CharRomLocale charRomLocale;

    // Active system profile. Initialised in the constructor to AppleIIPlus
    // (default for II+ probe); `applyProfile()` keeps it in sync.
    pom2::SystemProfile activeProfile;
    /// The colour pipeline the user had before a profile with an on-board Le
    /// Chat Mauve forced RGB on them, so leaving that profile gives it back
    /// (`Apple2Display::modeForProfileSwitch`). Not persisted: it only has to
    /// survive between two profile switches in one session.
    bool                      preBuiltinRgbModeSet_ = false;
    Apple2Display::HiResMode  preBuiltinRgbMode_ =
        Apple2Display::HiResMode::ColorCompositeOE;

    // Slot Config panel working-copy sync flag. Reset to false by
    // applyProfile()/restartEmulationFromSettings() so the next render
    // re-seeds the draft from the freshly-rebuilt slotCards[]; otherwise the
    // panel shows — and Apply persists — the previous profile's stale slots.
    bool slotDraftInited_ = false;
    pom2::MediaPanelPaths mediaPaths_;
    /// Changes on slot rebuild or session restore. Also used by SSC and FujiNet.
    uint32_t mediaPanelSeedGen_ = 0;
    /// Staged Chat Mauve model (Slot Config): seeded with the slot draft,
    /// counted as a pending change, persisted as `chatmauve_variant` on
    /// Apply. //c-class connectors take only the Adaptateur IIc and never
    /// stage it.
    std::string chatMauveVariantDraft_;
    /// Staged RamWorks aux size, -1 = nothing staged. Like the rest of Slot
    /// Config, it takes effect (and cold-boots) only on Apply.
    int         ramWorksDraft_ = -1;
    std::array<std::optional<std::string>, 2> videotermRomDraft_{};

    bool showAbout = false;
    // The last ROM-load result. False on first launch auto-opens the Welcome
    // panel (Help → Welcome), and it and the screen show firmware recovery
    // actions.
    bool romLoaded_       = false;
    pom2::DiskWaitingForRom diskWaitingForRom_;   ///< asked for with no ROM (RomOfferText.h)
    // Apple ][+ photo of the About dialog, loaded on first open; freed in
    // ~MainWindow. `Tried_` blocks reload attempts if the file is missing.
    unsigned aboutImageTex_ = 0;
    int      aboutImageW_   = 0;
    int      aboutImageH_   = 0;
    bool     aboutImageTried_ = false;
    // The Thank you window's pictures (French Touch's logo, the Apple II
    // logo, the photos and the projects' logos: ThanksPictures.h), loaded
    // as the credits roll over them; freed in ~MainWindow.
    std::unique_ptr<pom2::ThanksPictures> thanksPictures_;

    // Clickable keyboard with the machine's photo and measured hotspot table.
    // Lazy-loaded per skin and freed like the About photo.
    std::unique_ptr<pom2::Keyboard_ImGui> keyboardPanel;
    unsigned     kbImageTex_   = 0;
    unsigned     cardMonitorTex_ = 0; int cardMonitorTexW_ = 0, cardMonitorTexH_ = 0;   // MainWindow_CardMonitor.cpp
    /// The Apple II Screen's dock node (0 when floating), where a card's
    /// monitor opens as a tab; frames left to keep the screen tab selected.
    unsigned     screenDockId_ = 0;
    int          focusScreenFrames_ = 3;
    /// The cards with a picture of their own (CardVideoSource.h): the one the
    /// Card Monitor panel shows, by "<slot>:<catalog key>", and that name on
    /// the last frame — the tab offers itself when it changes, not when a
    /// rebuild re-creates the same card (MainWindow_CardMonitor.cpp). With
    /// two monitor-capable cards the panel shows, each frame, whichever of
    /// the pair is NOT on the Apple II Screen.
    pom2::CardVideoSource* cardPanelSource_ = nullptr;
    std::string  cardPanelKey_;
    std::string  cardScreenKey_;   // "<slot>:<key>" of the display's card source
    std::string  lastCardMonitorKey_;
    std::vector<uint32_t> cardMonitorPixels_; uint64_t cardMonitorEpoch_ = 0;   // whose picture
    int          kbImageW_     = 0;
    int          kbImageH_     = 0;
    bool         kbImageTried_ = false;
    std::string  kbImageError_;
    std::string  kbImageResource_;
    /// Was the keyboard window open last frame? The latch release on close is
    /// edge-triggered on this: `keyboardPanel` is never destroyed once built,
    /// so a level test would keep firing for the rest of the session.
    bool         kbPanelWasOpen_ = false;

    // ── Open-Apple / Solid-Apple: TWO independent sources ────────────────
    // $C061/$C062 bit 7 is one wire pressed by the host's Left/Right Alt
    // (onKey) and by the on-screen keyboard's latches (renderKeyboardPanel).
    // The halves are held apart and OR'd at the point of use so neither
    // writer can release the other. Rules: `AppleKeyLatch.h`.
    pom2::AppleKeyLatch appleKeys_;
    pom2::keychord::ShiftedChars shiftedChars_;   // the layout's Shift+key, for OA chords
    /// Memo for the 3.5" panel's "Convert to writable .po" target name, one
    /// entry per drive: the mounted WOZ path, and the free `.po` name it
    /// resolved to (`freePoNameFor` stats the filesystem, too slow per frame).
    /// Display only: `convertWoz35ToPo` re-resolves the name at conversion
    /// time, so a stale memo can never misdirect a write.
    std::string  convertSrc_[3];
    std::string  convertDst_[3];

    pom2::kiosk::Kiosk kiosk_;
    struct KioskHost;
    void updateKioskMenu();
    void closeKioskMenu();

    // Windowed geometry saved when entering kiosk, restored on exit.
    // -1 width = "nothing saved yet" (started in kiosk from the CLI).
    int  savedWinX_ = 0, savedWinY_ = 0, savedWinW_ = -1, savedWinH_ = 0;
    bool savedWinMaximized_ = false;
    /// Persist the current windowed geometry into Settings (`window_x/y/w/h`,
    /// `window_maximized`) and restore it back into the members, so that a
    /// quit from kiosk, or a `--kiosk` launch toggled to the GUI, still has
    /// a windowed geometry to return to.
    void saveWindowGeometryToSettings();
    bool loadWindowGeometryFromSettings();

public:
    /// Measure the live window and fold it into Settings. MUST be called
    /// while GLFW is still initialised: after glfwTerminate() every
    /// glfwGetWindow* call is a no-op that zeroes its out-params. main()
    /// calls it, then destroys the MainWindow (whose destructor needs the GL
    /// context), then terminates GLFW.
    /// No-op in kiosk (the live geometry is full-screen) and when the
    /// session is settings-read-only.
    void captureWindowGeometryNow();
    const auto& configProfileRestart() const { return configProfileRestart_; }

private:

    // One-shot dedup for the "pad bound / gamepad-mapped" diagnostic log.
    int  loggedJoyHost_    = -2;   // -2 = never logged
    bool loggedJoyGamepad_ = false;

    // In-game D-pad → Apple II arrow keys: what is held. The keyboard's own
    // auto-repeat repeats them. Index 0..3 = up/down/left/right.
    bool   padArrowHeld_[4]  = { false, false, false, false };

    // The slots auto-provisioned for a boot (ensureHdvCardForBoot,
    // ensureSmartPortCardForBoot) are marked in `storageCoordinator_`, which
    // keeps them out of the persisted settings.

#ifdef __EMSCRIPTEN__
    std::string browserResetBootImage_;
#endif

    // ── Mouse Card host-input plumbing ───────────────────────────────
    // Apple II Screen widget rect, window-relative, updated every frame so
    // the GLFW cursor-pos callback (async to the render loop) can map a host
    // position onto Apple pixels. Geometry only — see `screenHovered_` for
    // who *owns* the pointer.
    ImVec2 screenRectMin{ 0, 0 };
    ImVec2 screenRectMax{ 0, 0 };
    // ImGui's z-order aware verdict on the screen widget, captured next to
    // the Image and cleared at the top of every `render()` so a collapsed or
    // hidden screen window cannot leave a stale `true`. `mouseGrabContext()`
    // uses this, never rect containment: a dropdown, popup or panel drawn
    // over the screen sits inside the rect, and its clicks would reach the
    // guest.
    bool screenHovered_ = false;
    // Last syncMouseAbsolute verdict: the guest cursor follows the host
    // pointer absolutely, so the host cursor is hidden over the screen.
    bool mouseAbsoluteActive_ = false;
    // Host cursor over the screen this frame should be hidden (set by
    // renderScreenWindow, consumed and cleared at the top of render()).
    bool hostCursorWanted_ = false;
    // What the browser canvas' CSS cursor currently is (Emscripten's GLFW
    // has no GLFW_CURSOR_HIDDEN, so the page hides it itself).
    bool hostCursorHidden_ = false;
    // Running 8-bit Apple II "mouse units" counter — mirrors MAME's
    // IPT_MOUSE_X/Y (0..0xFF wrapping; [D] mouse.cpp:160-164, 359-373 @ mame0289). The CARD
    // code (MouseCard::setHostMouse) takes the wrapped deltas; the MCU sees quadrature.
    uint8_t mouseAppleX = 0;
    uint8_t mouseAppleY = 0;
    // Last GLFW cursor position; used to compute per-frame deltas.
    double  lastMouseHostX = 0;
    double  lastMouseHostY = 0;
    bool    mouseInited    = false;
    bool    mouseButtonHeld = false;
    // Title-bar drag of the Apple II Screen window. The window is
    // `ImGuiWindowFlags_NoMove` so content clicks go to the Mouse Card and
    // never move it; while this is latched we apply `io.MouseDelta` to the
    // window pos ourselves.
    bool    screenDraggingByTitleBar = false;
    // Sub-tick accumulator: dx host pixels × (display.width()/widget_w)
    // = Apple-coord delta; the fraction carries across calls. The per-event
    // delta is clamped to ±127 (MCU's 8-bit signed wrap range) BEFORE it is
    // subtracted, so >127-tick events keep their residual for the next one.
    double  mouseSubAppleX = 0.0;
    double  mouseSubAppleY = 0.0;

    // ── Host-pointer capture ("mouse grab") ───────────────────────────
    // Policy in `MouseGrab.h`; this is the runtime state it reads. A grab is
    // a pure host-side mode, never snapshotted. A left click never captures
    // (a stale `mouse_click_to_grab` key in state.cfg is not read).
    bool mouseGrabbed_ = false;
    /// `lastFrameTime` deadline for the status bar's spelled-out "how to
    /// get out" hint beside the GRAB chip (never over the emulated screen).
    double mouseGrabHintUntil_ = 0.0;

    /// Snapshot the host/UI state the grab policy decides on: card plugged,
    /// captured, `screenHovered_`, voxel view.
    pom2::mousegrab::Context mouseGrabContext() const;

    /// Populate the SlotBus from `slot_1_card`..`slot_7_card` settings,
    /// instantiating each card with its slot number. An absent key takes the
    /// fresh-install map (`kDefaultCards[]`, SlotConfigurationCoordinator.cpp);
    /// built-ins, the //c rules and the single-instance policy come from
    /// `SlotConfigurationCoordinator::resolve`. Fills the `slotCards[]`
    /// index; no `*Card` pointer is cached.
    ///
    /// **The caller owns the state lock and proves it by passing its handle.**
    /// This must not lock for itself: `stateMutex` is a plain `std::mutex`, so
    /// re-entering it deadlocks. Callers: `applyProfile()` (steps 5-7) and the
    /// slot-config rebuild (both in `MainWindow_Slots.cpp`), and the
    /// constructor, before the worker starts.
    void plugSlotsFromSettings(const pom2::StateAccess& st);

    /// Install a session-only card under the machine lock and queue its link.
    /// No TCP or serial I/O is allowed until the caller releases the lock.
    void plugDeferredFujiNet(const pom2::StateAccess& st, int slot, bool serial,
                             const std::string& serialDevice, int tcpPort);

    /// Open queued links with the CPU worker stopped and no state lock held.
    /// Returns false when a link refused to open; `errOut`, when given,
    /// receives the first reason (the CLI turns it into an error, the rebuild
    /// paths only log it).
    bool startDeferredFujiNetLinks(std::string* errOut = nullptr);

    /// Join FujiNet link workers and SSC telnet listeners with stateMutex
    /// released. `SlotRebuildCoordinator::stopHostWorkers` runs this before
    /// `beginLocked` destroys the cards; a destructor join under the lock
    /// freezes the window.
    void stopSlotNetworkWorkers();

    /// Slots whose FujiNet card is plugged but whose link has not been opened
    /// yet. Drained by `startDeferredFujiNetLinks()`.
    std::vector<int> pendingFujiNetSlots_;

    /// Start the telnet listener of every SSC `plugSlotsFromSettings` plugged
    /// with a saved "listening" state. Same contract as
    /// `startDeferredFujiNetLinks`: no lock held, CPU worker stopped. A bind
    /// failure is logged; the card stays usable with nothing on the far end.
    void startDeferredSscListeners();

    /// (slot, port) of the SSC listeners queued by `plugSlotsFromSettings`.
    /// Drained by `startDeferredSscListeners()`.
    std::vector<std::pair<int, uint16_t>> pendingSscListeners_;

    /// A `--fujinet` request from the command line, kept so every slot rebuild
    /// can reproduce it. Slot 0 = no request. NOT persisted to `slot_N_card`:
    /// a one-shot CLI card must not leak into the user's saved slot config.
    bool        cliSlotOverridesPending_ = false;
    int         cliFujiNetSlot_ = 0;
    bool        cliFujiNetSlotExplicit_ = false;
    bool        cliFujiNetSerial_ = false;
    std::string cliFujiNetSerialPath_;
    int         cliFujiNetPort_ = 1985;

    // ── Audio-source ownership ───────────────────────────────────────────
    // AudioDevice keeps raw AudioSource pointers and dereferences them from
    // the miniaudio callback thread every ~5 ms, while the sources are owned
    // by the slot cards the SlotBus destroys on every rebuild. Teardown must
    // unregister EVERY source ever registered, or the audio thread calls
    // through freed memory: it drives off the inventory in
    // `audioCoordinator_`, never off the cards (several can coexist).
    /// Add `src` to the audio device and remember it for teardown. No-op on
    /// a null source or when the audio device is unavailable.
    void registerAudioSource(AudioSource* src);
    /// Remove every source added via registerAudioSource(). MUST run before
    /// `slotBus().clear()` destroys the owning cards.
    void unregisterAllAudioSources();

    // ── Disk insert+boot routing (shared by Disk Library UI + CLI) ───────
    // Each takes the state lock internally.
    void setHostFolderSync(int slot, int bay, bool on);   // the "Sync to host folder" tick
    /// Route a 3.5" image to the //c+ on-board hub or a SmartPort card
    /// unit `driveIdx`, auto-creating a SmartPort35Unit if needed.
    bool routeMount35 (int driveIdx, const std::string& path, std::string& errOut);
    /// Route an HDV image to the ProDOSHardDiskCard or a SmartPort card's
    /// unit 0, auto-creating a SmartPortHdvUnit if needed. `bootSlotOut`
    /// receives the slot to boot from.
    bool routeMountHdv(const std::string& path, int& bootSlotOut,
                       std::string& errOut, std::string* noticeOut = nullptr);
    /// The primary HDV-class block device: the MAME-faithful CffaCard when
    /// plugged, else the synthetic ProDOSHardDiskCard, else nullptr. For
    /// anything that must touch EVERY block card (eject-all, auto-turbo,
    /// Internal Disks & Media) use `blockCards()`.
    pom2::ProDOSBlockCard* hdvDevice() const;
    /// ALL plugged ProDOS block-device cards (synthetic HDV + MAME-faithful
    /// CFFA), sorted by slot ascending, read from the SlotBus.
    std::vector<pom2::ProDOSBlockCard*> blockCards() const;
    /// Live card topology, resolved from the SlotBus on demand; "primary" is
    /// the lowest slot. Like `blockCards()`, UI thread only: every topology
    /// writer runs there. Storage cards' STATE goes through
    /// `storageCoordinator_`, which takes the machine lock.
    std::vector<DiskIICard*> diskIICards() const;
    std::vector<SuperSerialCard*> serialCards() const;
    SuperSerialCard* primarySerialCard() const;
    DiskIICard* primaryDiskII() const;
    ProDOSHardDiskCard* primaryHdvCard() const;
    pom2::SmartPortCard* primarySmartPortCard() const;
    /// Flush every slot-owned medium before a profile/slot rebuild. Returns
    /// false without destroying cards so dirty RAM remains retryable.
    bool flushSlotMedia(std::string& err);
    /// Ensure the config can host an HDV image: returns the slot of an
    /// existing HDV or SmartPort card, or plugs a fresh ProDOSHardDiskCard
    /// into a free slot (preferring slot 7) and returns that. Used by the
    /// CLI/kiosk launcher so `POM2 game.hdv` boots even when the saved slot
    /// config has only Disk II cards. Returns -1 if no free slot exists.
    /// NOT persisted — the saved slot configuration is left untouched.
    int  ensureHdvCardForBoot();
    /// Same contract for 3.5" media: returns the slot of an existing
    /// SmartPort card, or plugs a fresh Liron-class SmartPortCard into a
    /// free slot (preferring the conventional slot 5) and returns that.
    /// Returns -1 when no free slot exists, or on a `noPhysicalSlots`
    /// profile that has no built-in SmartPort to speak of. Shared by the
    /// Floppy Emu panel and the drag-drop / CLI insert+boot path.
    /// NOT persisted — the saved slot configuration is left untouched.
    int  ensureSmartPortCardForBoot();

    void renderMenuBar();
    void renderToolbar();
    void switchToolbarCharRom(pom2::CharRomLocale wanted);
    void restoreJoystickSettings();
    void saveJoystickSettings(int joyportMode);
    void renderStatusBar();
    void renderScreenWindow();
    void activateFujiNetConfigHost(int row);
    /// Draw the Apple II framebuffer texture into the current ImGui window's
    /// content region, scaled + centred (letterboxed) per `aspectMode`.
    /// Shared by the screen window and the kiosk path. Updates
    /// screenRectMin/Max for Mouse Card routing.
    void drawScreenImage();
    /// Kiosk render path: one borderless full-viewport window, screen only.
    void renderKiosk();
    void renderMemoryViewerWindow();
    // Memory map visualisations — implemented in MainWindow_MemoryMaps.cpp.
    void renderBankViewer(pom2::PanelId id);
    void renderMemoryBarWindow();
    void renderMemoryBarHorizontalWindow();
    void renderMemoryGridWindow();
    void renderCassetteDeckWindow(float deltaSeconds);
    void renderHgrPaintWindow();
    void renderHgrSpriteWindow();
    pom2::DiskInspectorWindow diskInspector_;   // Tools ▸ Disk Inspector
    void renderPageMonitorWindow();   // MainWindow_PageMonitor.cpp, with the three below
    hgrpaint::PageMonitorView& pageMonitorView(); void restorePageMonitorSettings(); void savePageMonitorSettings();
    void restorePrinterSettings();   // MainWindow_Printer.cpp
    void finishPrinterAtQuit();
    void renderTextEditorWindow(); void restoreTextEditorSettings(); void saveTextEditorSettings();   // MainWindow_TextEditor.cpp
    void renderRewindWindow(float deltaSeconds);
    // Drive hold-to-rewind from the combined input sources (F6 key + toolbar
    // button). Edge-detected against rewindHeldPrev_ — call once per frame.
    void driveRewindHold(bool held);
    void toggleMachinePause();
    void renderTapeFileDialogs();
    /// First-launch offer to fetch the ROMs a package does not carry
    /// (MainWindow_RomOffer.cpp). Asked once, remembered in settings.
    void renderRomDownloadOffer();
    void renderMissingFirmwareNotice();
    void reloadMissingFirmware();
    void startMachineAfterRomImport();   ///< only if it had no ROM
    void bootDiskThatWaited();   ///< every frame: diskWaitingForRom_, once a ROM is loaded
    void openRomSetup(bool download);
    void finishRomDownload();   ///< every frame: pom2::romDownloadEnd once one ended, an import's start
    /// Built on first use, with its rescan listener (romsMayHaveChanged).
    pom2::RomStatus_ImGui& ensureRomStatusPanel();
    /// A dump may have arrived (import, drop, download, Rescan): re-read what
    /// is otherwise looked for once at start-up — the SSI 263 parameter ROM,
    /// taken live (AudioCoordinator::refreshSsi263Voice).
    void romsMayHaveChanged();
    bool romOfferChecked_ = false;
    bool romOfferPending_ = false;   ///< asked, not answered yet (PersistentModal.h)
    int  romOfferMissing_ = 0;
    int  romOfferFrame_ = -2;   ///< last frame that drew the offer: a drop goes through it
    /// The machine a ROM-less window waits for (activeProfile is then the ][+ fallback).
    pom2::SystemProfile profileAwaitingRom() const;
    bool romPanelForDownload_ = false;   ///< ROM Status is open for a download
    void renderPasteFileDialog();
    bool sessionMachineActive_ = false;
    int  cliSpeedBudget_ = 0;           ///< noteCliSpeedOverride; 0 = none
    // Desktop shutdown while the window and its GL context still exist.
    void stopMachineForShutdown();
    bool savedForSessionEnd_ = false;   ///< saveForSessionEnd ran
    void releaseToolTextures();
    void releaseWindowTextures();

    // Constructor stages. The CPU worker starts only after profile resolution.
    std::optional<pom2::SystemProfile> loadStartupFirmware(bool forceIIPlus);
    void restoreStartupAudio();
    void configureStartupSlots(std::optional<pom2::SystemProfile> probed);
    void restoreStartupSettings();
    void restoreStartupVideoMode();
    void restoreFloppyEmuSettings();
    void restorePaintSettings();
    void restoreStartupDisplaySettings();
    void restoreSony35Media();
    void initializeControlServer();
    void restoreStartupProfile(std::optional<pom2::SystemProfile> probed, bool forceIIPlus);
    void applyStartupMachineSettings();

    void initializeSessionLoader();
    void runQuickSlot(pom2::QuickSlots::Action action, int slot);   // keys, menu, palette
    bool reconstructSessionMachine(const pom2::SessionArchive& session, std::string& error);
    void renderSessionFileDialog();
    void renderBrowserSessionMenu();
    // Host input recording (MainWindow_SessionFiles.cpp; the mechanics are
    // EmulationController_Input.cpp, the file InputRecording.h).
    void renderInputRecordingMenu();
    void pollInputRecording();          // each frame: save one that ended by itself, report a playback
    std::string inputRecordingStatusShown_;
    pom2::BrowserSessionStore browserSession_;
    void updateAutoTurbo();
    void renderDiskPanelWindow();
    std::unique_ptr<pom2::DiskCommander_ImGui> createDiskCommander();
    void renderDiskFileDialog();
    std::unique_ptr<pom2::DiskLibrary_ImGui> createDiskLibrary();
    void renderDiskLibraryWindow();
    void openDiskSwap();
    void renderDiskSwap();
    void renderDisk35PanelWindow();
    void renderDriveRackWindow();
    /// `explain`: a refusal opens the disk-refusal dialog (a drop and the
    /// rack's file picker both do).
    bool insertDriveRackImage(const pom2::DrivePicture& target, const std::string& path,
                              bool explain = true);
    /// Change a loaded drive to another disk of the same archive (its
    /// DrivePicture::diskSet). False with the reason shown when refused.
    bool swapDriveDisk(const pom2::DrivePicture& drive, const std::string& path);
    /// mediaSetOf() per loaded image, read once: the set of a cached image
    /// never changes, and collectDrivePictures() runs every frame.
    std::unordered_map<std::string, std::vector<std::string>> diskSetCache_;
    /// A disk the user tried to insert was refused: a dialog in the middle of
    /// the screen, with the reason, until OK (status-bar text is easy to miss).
    void showDiskRefusal(const std::string& path, const std::string& why);
    void renderDiskRefusal();
    std::string diskRefusalFile_, diskRefusalText_;
    bool diskRefusalPending_ = false;
    /// The empty drive that does take the refused disk, offered as a button.
    std::optional<pom2::DrivePicture> diskRefusalAlternative_;
    std::string diskRefusalPath_;
    /// Every drive of the machine as plain values, in the rack's order — the
    /// one list the Drives window and the File menu both draw from.
    std::vector<pom2::DrivePicture> collectDrivePictures(bool measureUsage = false);
    /// Help > Report a bug: a prefilled GitHub issue (BugReportUrl.h), with
    /// what the session can say by itself (MainWindow_BugReport.cpp).
    void openBugReport();
    std::vector<std::pair<std::string, std::string>> bugReportFacts();
    /// Help > Thank you: the credits, rolled like a film's (MainWindow_Thanks.cpp).
    void renderThanksWindow();
    bool  showThanks_   = false;
    bool  thanksPaused_ = false;
    float thanksScroll_ = -1.0f;   ///< < 0: start from the top at the next open
    float thanksHold_   = 0.0f;    ///< seconds the opening photograph still holds
    bool isCompactDriveProfile() const;
    /// Eject / write-protect / insert (opens the rack's picker) / mount one
    /// drive — the rack's actions, callable from any menu.
    void runDriveRackAction(const pom2::DrivePicture& drive,
                            pom2::DriveRackAction::Type type,
                            const std::string& path = std::string());
    /// File menu: one row per drive (insert when empty, eject / protect when
    /// loaded), built from collectDrivePictures().
    void renderFileMenuDrives();
    /// Display ▸ Color pipeline items, shared with the toolbar video popup.
    void renderColorPipelineItems();
    void renderDisk35FileDialog();
    void renderHdvPanelWindow();
    void renderHdvFileDialog();
    void renderSmartPortPanelWindow();
    void renderFujiNetPanelWindow();
    void servicePendingFujiNetBoot();

    /// Machine ▸ "Print screen": snapshot the framebuffer and hand the
    /// printer the ESC G bit-image stream a period driver would have sent.
    /// See PrinterScreenDump.h for why it is bytes and not pixels.
    void dumpScreenToPrinter();

    /// Copy the sheets ejected since the last call (printer lock held), then
    /// store them in the durable history with no lock held (the commit).
    void archiveNewPrinterPages(); void commitPrinterArchive();
    void renderChatMauvePanelWindow();
    void renderVidHdPanel(); bool vidhdPlugged() const; void noteVidHdControlPanelKey();   // MainWindow_VidHD.cpp
    /// VIA T1 / IFR / IER and the two AY-3-8910 register banks. Primary use:
    /// diagnose a silent IRQ-driven music driver (Ultima IV, Nox Archaist) by
    /// seeing whether its handler actually writes the AY registers.
    void renderMockingboardPanelWindow();
    /// The same with 4 AY-3-8913 banks, the mode (MB / Phasor / EchoPlus) and
    /// clockScale.
    void renderPhasorPanelWindow();
    /// SSI263 registers, current phoneme, A/!R and the duration countdown.
    void renderEchoPlusPanelWindow();
    void renderSscPanelWindow();
    void renderEthernetPanelWindow();
    void renderPrinterPanelWindow();
    void renderImageWriterWindow();
    /// Stream new bytes from the plugged printer interface card into the
    /// host-side ImageWriter. Called once per frame from the render loop.
    /// Source handover: PrinterFeedCursor.h, `PrinterCoordinator::prepareDrain`.
    void pumpImageWriter();
    void pumpMidiOut();
    void renderMidiSection();
    std::string midiPortSetting();
    void saveMidiTakeAtQuit(); void saveAudioTakesAtQuit();   ///< at quit, after the CPU worker stopped
    // Music and audio capture (MainWindow_Recording.cpp, AUDIO-013).
    void pumpRecording();
    void renderRecordingSection(); void stopAyCaptureForRebuild(Memory& mem);
    /// The LaserWriter's PostScript path: spool, render off-thread, adopt.
    void pumpPostScript(const std::vector<uint8_t>& fresh);
    /// Pattern-matcher + clock-readout bit counters: shows whether ProDOS
    /// walked the DS1216E magic key.
    void renderNoSlotClockPanelWindow();
    /// The card monitor switch + second monitor (MainWindow_CardMonitor.cpp).
    void renderCardMonitorPanel();
    /// A card with its own picture was plugged in `slot` as `key`: the Apple
    /// II Screen and the Card Monitor panel each take it or keep theirs
    /// (pom2::preferScreenSource / preferPanelSource). Under the lock.
    void plugCardVideoSource(pom2::CardVideoSource* card, int slot, const char* key);
    /// Before the bus drops its cards: both pointers go.
    void clearCardVideoSources();
    void applyCardMonitorSetting();
    void renderEzColorJumper();
    /// The UI polls for a resolved disk and boots it on the frame thread.
    pom2::MediaRequest urlFetch_;
    bool openUrlRequested_ = false;
    char urlInput_[512] = {};
    void renderOpenUrlPopup();
    /// File ▸ Save BASIC listing (MainWindow_BasicListing.cpp).
    void saveBasicListing();
    std::string basicListingStatus_;
    /// Apple //e keyboard window: lazy-loads the photo, draws it, and turns
    /// a clicked cap into a keystroke on the emulated machine.
    void renderKeyboardPanel();
    pom2::MediaDirectoryCache mediaDirs_;
    pom2::FloppyBrowserCache floppyBrowser_;

    /// Push the OR of the host-Alt and on-screen-keyboard sources to
    /// $C061/$C062. Every writer of either source calls this instead of
    /// touching `Memory::setOpenAppleKey` / `setSolidAppleKey` directly.
    void pushAppleKeys();
    /// Lazy-load the active machine's keyboard photo into `kbImageTex_`. Same
    /// once-only contract as `ensureAboutImageLoaded`.
    void ensureKeyboardImageLoaded();
    /// Abstraction Levels window: builds the live snapshot from the slot map
    /// + the card ROM-state accessors, draws it, and executes whatever
    /// boundary switch came back.
    void renderAbstractionPanel();
    /// Swap one slot card for its other-abstraction-level twin, in place.
    /// Finds the slot currently holding `fromKey`, persists `toKey` there and
    /// rebuilds the machine. False when `fromKey` is not plugged, Slot
    /// Configuration holds staged edits (refuseRebuildOverStagedSlots), or the
    /// rebuild was refused (the live machine is left intact either way).
    bool swapSlotCardVariant(const char* fromKey, const char* toKey);
    /// True (and says so on the status line) while Slot Configuration holds
    /// staged edits: a rebuild reseeds its draft and would drop them.
    bool refuseRebuildOverStagedSlots();
    /// Apply staged slot settings with a cold boot, rolling back settings on refusal.
    bool applySlotChanges(std::array<std::string, 8> draft,
                          std::string chatMauveVariant, int ramWorksBanks,
                          std::array<std::optional<std::string>, 2> videotermRoms = {});

    // Card shortcuts (graphics, MEGA Audio, Z80 / CP/M) onto the slot plan
    // (MainWindow_CardShortcuts.cpp); the policy — what is offered, which
    // slot, when to ask — is CardShortcutMenu.h, pinned by `card_shortcut_menu`.
    /// The machine as the policy sees it: profile, plan, saved Chat Mauve
    /// model, ROMs, Slot Config's staged edits.
    pom2::CardShortcutMachine cardShortcutMachine() const;
    /// Slot Configuration's staged-change count, 0 while its draft is unseeded.
    int  stagedSlotChangeCount() const;
    void renderGraphicsCardMenu();
    void renderZ80CardMenu();
    void renderMegaAudioMenu();
    /// The "which slot / discard staged edits?" confirmation. Called every
    /// frame after the palette, outside any menu (a popup opened inside a
    /// closing menu dies with it).
    void renderCardShortcutConfirm();
    bool runCardShortcutCommand(const std::string& id);
    void requestCardShortcut(const pom2::CardShortcut& choice,
                             const pom2::CardShortcutMachine& machine);
    void requestCardShortcutRemoval(int slot, const pom2::CardShortcutMachine& machine);
    /// Plug `c` into `slot` through applySlotChanges; on success an RGB card
    /// also switches the display to the RGB monitor.
    bool plugCardShortcut(const pom2::CardShortcut& c, int slot);
    /// Unplug the graphics / Z80 card in `slot` through applySlotChanges.
    bool unplugCardShortcut(int slot);
    /// The Chat Mauve is plugged: switch its model live, the Le Chat Mauve
    /// panel's path (no rebuild), persist it, show the RGB monitor.
    bool switchChatMauveModel(const std::string& variant);
    /// Display the RGB monitor, remembering the pipeline it replaced so
    /// unplugging the card from the menu gives it back.
    void showRgbMonitor();
    /// The RGB card has left the plan (removed, or replaced from the "which
    /// slot?" question): leave the RGB monitor for the pipeline it replaced.
    void leaveRgbMonitorWithoutCard();
    /// The Card Monitor switch (`card_monitor_switch`): 0 the card's soft
    /// video switch, 1 Apple video, 2 card video. The Card Monitor panel's
    /// radios and the Graphics card menu both set it here.
    void setCardMonitorSwitch(int sel);
    /// The Premium SoftCard //e tick: the saved option, or — in a loaded
    /// session, which never holds the aux-slot card — the live hardware.
    bool premiumSoftCardTicked();
    pom2::CardShortcutConfirm cardConfirm_;
    void applyCardShortcutAction(const pom2::CardShortcutAction& action,
                                 const pom2::CardShortcutMachine& machine);
    bool                     gfxRgbRemembered_ = false;
    Apple2Display::HiResMode gfxPreRgbMode_ = Apple2Display::HiResMode::ColorCompositeOE;
    /// An Abstraction-Levels toggle whose setting the MACHINE has to take (the
    /// CCS 7710 and DAN ][ firmware levels): stage it, rebuild, save the key
    /// only once the rebuild took it, and on a refusal put it back exactly as
    /// it was and say so. Rule: `pom2::applySettingWithRebuild`
    /// (SettingRebuild.h).
    void applyFirmwareToggle(const char* key, const char* value);
    void renderJoystickPanelWindow();
    /// Diagnostic panel for cursor-alignment tuning: host cursor position,
    /// Apple II Screen widget rect, Mouse Card 8-bit counter + sub-pixel
    /// accumulator, AppleWin HLE firmware state (iX/iY/clamps/mode), screen
    /// holes. Optional CSV log to `mouseInspectorLogPath`.
    void renderMouseInspectorWindow();
    void renderAudioMixerWindow();
    void updateDriveSoundBank();
    void renderNtscSettingsWindow();
    void renderVoxelSettingsWindow();
    void renderAiControlPanelWindow();
    void pollHostModifiers();
    void pollJoystickAndPushToMemory(double deltaSeconds);
    void renderAboutDialog();
    void renderWelcomePanelWindow();
    /// Lazy-loads `pic/Apple_II_plus.jpg` into `aboutImageTex_`. Silent no-op
    /// if ResourcePaths can't resolve it (kiosk builds, missing pic/ folder).
    void ensureAboutImageLoaded();
    /// Slot Configuration panel: per-slot card assignment (built-ins greyed).
    /// STAGED — edits land on Apply, which restarts the machine.
    /// Implemented in MainWindow_SlotPanel.cpp.
    void renderSlotConfigPanel();
    /// This machine's connector inventory (SlotConnectors.h), cached because
    /// building it allocates and the panel runs every frame. Rebuilt when the
    /// profile changes.
    std::vector<pom2::ConnectorSection> connectorLayout_;
    pom2::SystemProfile                 connectorLayoutProfile_{};
    bool                                connectorLayoutValid_ = false;
    /// Internal Disks & Media panel: the internal drives plus the mountable
    /// bays of every plugged storage card. IMMEDIATE — Mount / Insert / Eject
    /// act at once, hence a separate window from the staged Slot
    /// Configuration. Bay settings keys go only through
    /// StorageCoordinator::setMediaBayType / setMediaBayWriteBack, which own
    /// the auto-provision / host-folder guards.
    void renderMediaPanel();
    /// BMOW Floppy Emu panel — OLED-style SD browser + emulation-mode select.
    /// Routes the selected image into the matching controller card
    /// (DiskIICard / SmartPortCard units) per the device's current mode.
    void renderFloppyEmuWindow();
    /// Tear down the SlotBus and re-run plugSlotsFromSettings() (Slot
    /// Configuration's Apply). Stops the emulation worker around the rebuild
    /// so card destructors / constructors don't race the CPU thread.
    bool restartEmulationFromSettings();

    /// The two rebuild transactions proper. `applyProfile` and
    /// `restartEmulationFromSettings` wrap them: on an exception (ROM load,
    /// card constructor, remount) they call abandonSlotRebuild, since main()
    /// has no catch and a coordinator left in Rebuilding refuses every later
    /// Apply.
    void applyProfileTransaction(pom2::SystemProfile p);
    /// True while the constructor re-applies the saved profile: that switch
    /// must not persist (see MainWindow.cpp).
    bool restoringSavedProfile_ = false;
    std::optional<pom2::SystemProfile> launchProfile_;   // setLaunchProfile
    bool restartEmulationTransaction();
    /// Abandon a rebuild that threw: coordinator back to Stable, AI endpoints
    /// published again, the reason logged and shown. The machine stays
    /// paused — its card set is whatever the failed rebuild left — and
    /// applying again runs a full, fresh transaction.
    void abandonSlotRebuild(const char* what, const std::string& why);

    /// Resolve the CPU mode to use given the profile default + the
    /// `cpu_mode_override` setting. `auto` (default) → profile.defaultCpu;
    /// `nmos` → NMOS; `65c02` → CMOS. Logged to console on each apply.
    M6502::CpuMode resolveCpuMode(M6502::CpuMode profileDefault) const;

    /// Pick the motor-sound pitch multiplier for a profile: 1.4 on the
    /// //c-class profiles, 1.0 elsewhere (native MAME 5.25" samples).
    /// [F] Unknown: that the //c's internal drive spins up faster or
    /// sounds higher than a Disk II, and who made its mechanism, are
    /// asserted with no source; 1.4 is an ear setting. Settled by: a
    /// recording of a real //c internal drive next to a Disk II.
    static float floppyMotorPitchForProfile(pom2::SystemProfile p);

    // Paste helpers — feed text into the keyboard buffer.
    void pasteFromClipboard();
    void pasteFromFile(const std::string& path);

    // Save a native PNG with machine/display/CRT metadata under the user-data
    // screenshots directory. Numbering includes earlier PNG and PPM captures.
    void saveScreenshot(const std::string& libraryDisk = {});

    // Eject every loaded image (Disk II, HDV, SmartPort units, 3.5").
    void ejectAllDisks();
    /// Eject ONE bay, addressed by slot + index (Disk II drive, or media bay
    /// on a MountableMediaCard). Re-resolves the card through the SlotBus
    /// rather than trusting a cached pointer, clears whatever settings key
    /// would otherwise remount the image next launch, and leaves the medium
    /// mounted if its write-back save failed. Drives the status-bar chips.
    /// `slot < 0` names a //c+ on-board Sony 3.5" mechanism (`index` = its
    /// drive, 0 internal) — no slot card owns those.
    bool ejectMediaBay(int slot, int index, bool diskII);
    /// Carry out the ejects guest code asked for (SmartPort CONTROL code 4,
    /// `MountableMediaCard::requestGuestEject`), once a frame.
    void serviceGuestEjects();
    /// Write a read-only 3.5" WOZ out as a writable `.po` beside it, then
    /// mount the copy in the same drive with write-back on. The WOZ is left
    /// untouched. `useSmartPort35` picks the source the 3.5" panel is
    /// showing (SmartPort card units vs the //c+ on-board pair).
    bool convertWoz35ToPo(int drive, bool useSmartPort35);

    void uploadScreenTexture();

    // Feed an ASCII byte to Memory::queueKey(), which owns the strobe.
    void injectAscii(uint8_t ascii);
};

#endif // POM2_MAIN_WINDOW_H
