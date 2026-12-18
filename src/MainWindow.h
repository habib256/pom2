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

// MainWindow.h kept lean: only the headers strictly required by the
// public/private member types declared here. Card / panel / controller
// implementations are pulled in by MainWindow.cpp via include of their
// own headers. Changing a card or panel header recompiles its own TU
// (and MainWindow.cpp), not every TU that touches MainWindow.h.
//
// `M6502.h` stays because `M6502::CpuMode` appears in the
// `resolveCpuMode` signature below — nested enums can't be forward-
// declared. `SystemProfile` is reachable via an opaque enum-class
// forward decl, no SystemProfile.h needed here.

#include "AyTracePanel.h"
#include "DiskInspector_ImGui.h"
#include "BrowserSessionStore.h"
#include "M6502.h"
#include "Apple2Display.h"  // HiResMode (toolbar color/mono toggle remembers submode)
#include "Mat4.h"           // pom2::OrbitCamera member (3D voxel view)
#include "AppleKeyLatch.h"
#include "HostAltKeys.h"
#include "KeyChord.h"
#include "KeyboardJoystick.h"
#include "MousePaddleButtons.h"  // pom2::mousepaddle (issue #26)
#include "MouseGrab.h"      // pom2::mousegrab::Context (mouseGrabContext)
#include "Pom2Theme.h"      // pom2::UiAccent member (View ▸ Interface)
#include "PostScriptRender.h" // pom2::PostScriptSpooler member (LaserWriter)
#include "PrinterScreenDump.h" // pom2::ScreenDumpOptions member
#include "PanelRegistry.h"  // pom2::PanelRegistry member (the panel table)
#include "SlotConnectors.h" // pom2::ConnectorSection member (Slot Config)
#include "CardShortcutMenu.h" // pom2::CardShortcutPlan member (card shortcut menus)
#include "UserLayouts.h"    // pom2::layouts::State member (View ▸ Layout)
#include "RetroArtwork.h"
#include "DriveRackFilePicker.h"
#include "SessionFilePicker.h"
#include "QuickSlots.h"       // pom2::QuickSlots member (quick save / load)
#include "ConfigProfileStore.h" // pom2::ConfigProfileEntry (the profile picker)

#include "imgui.h"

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
#include <thread>
#include <atomic>

struct GLFWwindow;

class Apple2Display;
class AudioSource;
class ClockCard;
class DiskIICard;
class EmulationController;
// The state-lock handle (EmulationController.h). Forward-declared rather
// than included for the same reason as EmulationController itself — this
// header stays outside that include cone; see `emul()` below.
namespace pom2 { class StateAccess; }
namespace pom2 { class ThanksPictures; }
namespace pom2 { class MouseCoordinator; }
namespace pom2 { class PrinterCoordinator; }
namespace pom2 { class MidiOutputCoordinator; struct MidiOutByte; }
namespace pom2 { class AudioCaptureRing; class WavFileWriter; namespace aymusic { struct Capture; } }
namespace pom2 { class AudioCoordinator; }
namespace pom2 { class DevicePanelCoordinator; }
namespace pom2 { class StorageCoordinator; }
namespace pom2 { class SlotCardFactory; }
namespace pom2 { class SlotRebuildCoordinator; }
namespace pom2 { class SlotConfigurationCoordinator; struct SessionArchive; }
namespace pom2 { class SlotProvisioningCoordinator; }
namespace pom2 { class DebugCoordinator; }
namespace pom2 { class NetworkCoordinator; }
class JoystickInput;
class LeChatMauveCard;
class EchoPlusCard;
class EchoPlusTMS5220Card;
class GrapplerCard;
class MockingboardCard;
class MouseCard;
class MouseCardAppleWin;
class PhasorCard;
class PrinterCard;
class ProDOSHardDiskCard;
class SlotPeripheral;
class SuperSerialCard;

namespace pom2 {
    class AiControlServer;
    class CassetteDeck_ImGui;
    class Rewind_ImGui;
    class Disk35Controller_ImGui;
    class NtscPostProcessor;
    class CrtEffectStack;
    class Voxel3DRenderer;
    struct NtscParams;
    namespace crt { class Overrides; }
    class DiskController_ImGui;
    class DiskLibrary_ImGui;
    class CffaCard;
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
    class FloppyEmuDevice;
    class FloppyEmu_ImGui;
    class ImageWriter;
    class ImageWriter_ImGui;
    class UthernetCard;
    class UthernetIICard;
    class FujiNetCard;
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
class MemoryViewer_ImGui;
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
    /// `forceIIPlus`: when true, skip the auto-probe for `roms/apple2e.rom`
    /// even if it is present and load `roms/apple2.rom` instead. Used by
    /// the `--ii-plus` CLI flag to fall back to II+ mode for software
    /// (e.g. Copy II Plus 8.3) that boots cleanly under the legacy ROM.
    explicit MainWindow(bool forceIIPlus = false);
    /// The machine the COMMAND LINE asked for (`--ii-plus`, `--preset`). It
    /// is remembered because a ROM-less start cannot apply it: "Reload ROM"
    /// after the download must come up on that machine, not on the saved or
    /// default profile.
    void setLaunchProfile(pom2::SystemProfile p) { launchProfile_ = p; }
    ~MainWindow();

    /// Apply a system profile via full cold-reset. Stops the CPU worker,
    /// wipes RAM + soft switches, reloads the profile's ROM + char ROM,
    /// re-plugs the slot cards (preserving currently-mounted disk/HDV
    /// paths so the user can boot the same media under a different
    /// Apple II model), flips the CPU type to the profile default
    /// (overridable via the `cpu_mode_override` setting), and lets the
    /// CPU restart from the new reset vector. Persists the chosen
    /// profile to settings so subsequent launches default to it.
    void applyProfile(pom2::SystemProfile p);
    pom2::SystemProfile currentProfile() const { return activeProfile; }

    /// Defined out-of-line in MainWindow.cpp — `controller` is a
    /// `unique_ptr<EmulationController>` here, so dereferencing it
    /// inline would require EmulationController.h. Keeping the body in
    /// the .cpp lets every translation unit that includes MainWindow.h
    /// stay clear of the EmulationController include cone.
    EmulationController& emul();
    Apple2Display&       displayRef();

    /// Read/write the Le Chat Mauve "Dragon Wars compatibility" toggle
    /// from main()'s Phase-B CLI handler. No-ops (returns false) when no
    /// LeChatMauveCard is plugged at boot. Persists to Settings so the
    /// next session picks it up automatically.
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
    bool mouseGrabbed() const { return mouseGrabbed_; }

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
    // Public so main() can drive it from `POM2_AUTO_BOOT_HDV` for headless
    // trace capture without going through the File menu.
    void bootHdvImage();

    /// Mount `path` into the slot matching its type (5.25" Disk II / 800K
    /// 3.5" / ProDOS HDV, via `classifyDiskForSlot`) under the currently
    /// active profile + slot config, then cold-boot from it. Returns true
    /// on success; on failure `errOut` carries the reason. Drives both the
    /// Disk Library "insert + boot" buttons and the CLI positional-disk /
    /// `--kiosk` launcher. Must run on the UI thread (takes the state lock
    /// internally between frames).
    /// Play a `.pom2rec` recording of host input (File menu, a drop, the
    /// command line): its session, then its inputs (InputRecording.h).
    bool playInputRecordingFile(const std::string& path);
    bool insertAndBootImage(const std::string& path, std::string& errOut);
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
    /// II's `drive` (0 = drive 1, 1 = drive 2) — no address fields, the
    /// medium an `INIT` has to create rather than overwrite. Not the same
    /// as mounting a zero-filled image, which every loader nibblizes into a
    /// perfectly formatted disk (see `DiskImage::eraseSurface`).
    ///
    /// `path` empty generates a name under the 5.25" library folder that
    /// cannot collide with an existing file; a caller-supplied path is
    /// created and refused if it already exists — "new blank disk" must
    /// never land on somebody's only copy of a game. Either way `pathUsed`
    /// comes back with the file the drive is backed by, which is where the
    /// guest's format is written when it happens.
    ///
    /// The unformatted state is NOT persistable — a .dsk cannot say "no
    /// address field here" — so a session that ends before the guest formats
    /// the disk comes back with an ordinary formatted-to-zeros image in the
    /// drive. Both callers say so where the user can read it.
    ///
    /// Drives the Disk Library's "New blank diskette" button and the CLI's
    /// `--blank-disk`. UI thread only, like every other mount here.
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
    /// desktop; public because the browser build has no destructor moment —
    /// main() never returns there — and drives this from the frame loop's
    /// heartbeat and the page's own lifecycle events instead. Idempotent, and
    /// a no-op on disk when nothing changed since the last call.
    ///
    /// `flushMedia` (default true, which is what the browser heartbeat wants)
    /// runs the media flush first. The desktop quit path passes false: it
    /// flushed under the lock in `~MainWindow` moments earlier, and quitting
    /// used to flush twice — once locked, once not.
    void persistSession(bool flushMedia = true, bool publishSettings = true);
    void restoreConfigProfileSpeed();
    void noteCliSpeedOverride(int budget) { cliSpeedBudget_ = budget; }   ///< persistSession has why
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
    /// `slot` is IN/OUT. When `slotExplicit` is false it is only a preference:
    /// slot 7's first-run default is the Le Chat Mauve, so a bare `--fujinet`
    /// would otherwise always be refused for a slot the user never chose. In
    /// that case POM2 falls back to the first free slot (7→1) and writes it
    /// back. An EXPLICIT `--fujinet-slot N` that is occupied stays an error:
    /// destroying a live card would race the CPU worker, and silently evicting
    /// the user's Disk II would be worse than an error message.
    ///
    /// The request is REMEMBERED, so `plugSlotsFromSettings()` can re-apply it
    /// after every slot rebuild. Without that a `--preset` on the same command
    /// line destroyed the card moments after this returned true: applyProfile
    /// clears the SlotBus and re-seeds strictly from the `slot_N_card` keys,
    /// which a one-shot CLI card deliberately never writes.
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

    /// Kiosk mode: chrome-free full-screen — render() draws only the Apple
    /// II screen (no menu bar, toolbar, panels or dialogs). Set by main()
    /// from the `--kiosk` CLI flag before the first render.
    /// Set the kiosk flag WITHOUT touching the window (startup path —
    /// main() has already created the window full-screen when `--kiosk`
    /// was passed).
    /// Startup path: sets BOTH the live flag and `launchedInKiosk_`, and
    /// puts Settings into read-only mode (central suppression — a
    /// `--kiosk` session must never write state.cfg from ANY of the ~20
    /// UI save sites, not just the few that remember to check).
    /// Out-of-line: Settings is only forward-declared here.
    void setKioskMode(bool k);
    bool kioskMode() const { return kiosk_; }
    /// Whether settings writes are suppressed. True while in kiosk, and
    /// for the WHOLE session when launched with `--kiosk` (see
    /// `launchedInKiosk_`) — toggling to the GUI to look around must not
    /// silently start rewriting the user's state.cfg.
    bool settingsReadOnly() const { return kiosk_ || launchedInKiosk_; }

    /// Runtime GUI ↔ kiosk transition: flips the flag AND moves the GLFW
    /// window between exclusive full-screen and its previous windowed
    /// geometry. The emulated machine is NOT touched — kiosk is purely a
    /// windowing + render-path + settings-write-suppression mode, so the
    /// switch is instant and loses no state (no snapshot round-trip
    /// needed). Safe to call with no window bound (headless tests): it
    /// then only flips the flag. Returns the new state.
    bool toggleKioskMode();
    /// Explicit form of the above.
    void setKioskModeRuntime(bool k);

private:
    // Owning members held by unique_ptr so the include of each subsystem
    // header stays in MainWindow.cpp. Constructor / destructor defined
    // out-of-line for the same reason (unique_ptr<T> destruction needs
    // T to be a complete type).
    std::unique_ptr<EmulationController>          controller;
    std::unique_ptr<Apple2Display>                display;
    // Toolbar color↔mono toggle remembers the last mode on each side, so
    // round-tripping preserves the user's specific submode (e.g. Mono Green
    // ↔ Color 4-bit) rather than snapping to a single default each way.
    Apple2Display::HiResMode lastColorHiResMode_ = Apple2Display::HiResMode::ColorNTSC;
    Apple2Display::HiResMode lastMonoHiResMode_  = Apple2Display::HiResMode::MonoWhite;
    /// Owns the memory viewer and its two-phase contract: the snapshot is
    /// read under the machine lock, staged edits are flushed after it is
    /// released. Flushing inline would self-deadlock — the write sink
    /// re-takes the same non-recursive mutex.
    std::unique_ptr<pom2::DebugCoordinator>       debugCoordinator_;
    /// Run-control debugger panel. All of its state and every decision it
    /// makes live in Debugger_ImGui — MainWindow only owns it and shows it.
    std::unique_ptr<pom2::Debugger_ImGui>        debuggerPanel;
    std::unique_ptr<pom2::ScreenInspector_ImGui> screenInspector_;
    std::unique_ptr<pom2::MemoryHeatmap_ImGui>   memHeatmap_;
    int screenRenderedFrame_ = -1;   ///< ImGui frame of the last display render
    std::unique_ptr<pom2::Settings>               settings;
    std::unique_ptr<pom2::CassetteDeck_ImGui>     cassetteDeck;
    std::unique_ptr<pom2::Rewind_ImGui>           rewindPanel_;
    // One panel per Disk II card, in diskCards order. diskPanel is the
    // primary (lowest-slot) panel used by the legacy menu.
    std::vector<std::unique_ptr<pom2::DiskController_ImGui>> diskPanels;
    pom2::DiskController_ImGui*                              diskPanel = nullptr;
    std::unique_ptr<pom2::Disk35Controller_ImGui> disk35Panel;
    std::unique_ptr<pom2::DiskLibrary_ImGui>      diskLibrary;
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
    // control-language interpreter) and its paper-tray window. The
    // printer is downstream of whatever printer *interface* card is
    // plugged — `pumpImageWriter()` streams that card's spool into it.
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
    // All plugged Disk II cards, sorted by slot ascending. `diskCard`
    // (below) is the primary alias = `diskCards.empty() ? nullptr :
    // diskCards.front()`. Most legacy code paths use `diskCard` directly
    // (auto-turbo, AI control attach, menu Eject); the panel render loop
    // iterates `diskCards`.
    /// Host-mouse boundary: resolves both mouse implementations from the
    /// live SlotBus under the machine lock and publishes immutable inspector
    /// snapshots. Owns no card pointer.
    std::unique_ptr<pom2::MouseCoordinator> mouseCoordinator_;

    /// Host network policy: resolves the FujiNet card under the machine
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
    /// Wall-clock seconds since the last PostScript byte, so a driver that
    /// ends its job by simply stopping still gets a page. There is no
    /// end-of-file on a serial line — somebody has to decide, and a short
    /// idle is the least surprising rule.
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
    /// snapshot copied from the live SlotBus. `slotCards[]` used to be all
    /// three at once.
    std::unique_ptr<pom2::SlotConfigurationCoordinator> slotConfigCoordinator_;

    /// Session-only boot provisioning: the HDV/SmartPort preference order,
    /// the //c-class rule, free-slot choice and the non-persistent marking,
    /// shared by the CLI, drag-and-drop and Floppy Emu paths.
    std::unique_ptr<pom2::SlotProvisioningCoordinator> slotProvisioningCoordinator_;

    // The storage aliases are gone. `diskIICards()` / `primaryDiskII()` /
    // `primaryHdvCard()` / `primarySmartPortCard()`
    // resolve them from the live SlotBus, and every mutation goes through
    // `storageCoordinator_` under the machine lock.
    // Plural alias: the //c built-in lineup ships TWO SSC-compatible
    // serial ports (printer + modem). `sscCard` is the primary alias =
    // `sscCards.empty() ? nullptr : sscCards.front()` (kept for legacy
    // callers like SnapshotIO + AI control). Multi-instance code paths
    // (menu, panel tabs, settings persistence) iterate `sscCards`.
    // The SSC aliases are gone; `serialCards()` reads the live bus. The //c
    // ships TWO SSC-compatible ports (printer + modem), so this is genuinely
    // plural, and the primary is simply the lowest slot.
    // Both mouse implementations (MouseCard, MouseCardAppleWin) are reached
    // through `mouseCoordinator_`, never through a retained alias: a slot
    // replacement or a profile switch destroys the card, and the aliases were
    // read from GLFW callbacks that hold no lock. The coordinator re-resolves
    // from the live SlotBus under lockState() on every capture and route.
    // The four audio-card aliases are gone. They were "last one plugged wins"
    // and so were never a complete inventory: several of these types are
    // distinct catalog keys that CAN coexist ("mockingboard" = Variant::AC in
    // one slot and "mockingboard_c" = Variant::SoundII in another, which the
    // single-instance uniqueness rule does not merge), and the mixer showed
    // only one of them. `audioCoordinator_` enumerates every live instance.
    // PrinterCard / GrapplerCard / the FujiNet printer unit / the SSC printer
    // tap are the four things that can feed the ImageWriter. All four are
    // reached through `printerCoordinator_`, which resolves them under the
    // machine lock and owns the feed-cursor handover — the panel used to read
    // a spool through a bare alias while the CPU thread appended to it.
    // Ethernet. Both are multi-pluggable in principle but the panel and
    // settings track one of each — two NICs on one virtual network is a
    // configuration nobody asks for, and each would need its own MAC.
    // The FujiNet card is reached through `networkCoordinator_`, which
    // resolves it from the live SlotBus under the machine lock. It owns a
    // listening socket or an open serial device and a worker thread, so an
    // alias to it was the worst of the eighteen to hold across a rebuild.
    /// Status of the Mouse Card ROM probe — used by the Slot
    /// Configuration UI to indicate whether 'mouse' is selectable.
    /// "" = not yet probed, "loaded: <paths>" = ready, otherwise the
    /// failure message.
    std::string                  mouseRomStatus;

    /// Canonical per-slot card-type strings, as resolved by
    /// `plugSlotsFromSettings()` (and persisted on shutdown). Index 0 is
    /// the language-card slot and is always empty here.
    /// Values: "", "diskii", "hdv", "ssc", "clock", "chatmauve", "mouse".
    std::array<std::string, 8> slotCards{};

    std::unique_ptr<JoystickInput> joystick;
    GLFWwindow*                    window = nullptr;

    unsigned int screenTexture = 0;     // GL texture name (lazy)
    int          screenTextureWidth  = 0;
    int          screenTextureHeight = 0;
    // OpenEmulator-style composite NTSC shader pipeline. Lazily
    // initialised on the first frame the user selects ColorCompositeOE;
    // stays alive across mode toggles so persistence state isn't lost
    // when the user briefly flips to another mode and back.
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
    // Universal CRT effect stack (Phase 3): applies the same scanline /
    // shadow-mask / barrel / persistence / BCS layers to the framebuffer of
    // ANY colour mode (not just ColorCompositeOE). Opt-in via the menu;
    // shares the NtscParams driven by the CRT Settings panel. Lazily
    // initialised. Always runs for non-OE pipelines (OE bakes its own
    // effects in its demod shader).
    std::unique_ptr<pom2::CrtEffectStack> crtFx;
    // 3D voxel view (MicroM8 "Voxel Cube"): rebuilds the presented framebuffer
    // as an upright 4:3 slab of equal-depth instanced cubes, viewed by an orbit
    // camera (left-drag / wheel). Orthogonal to the colour pipeline — works on
    // any HiResMode. Lazily initialised; off (persisted under `show_3d_voxel`).
    std::unique_ptr<pom2::Voxel3DRenderer> voxel3d_;
    pom2::OrbitCamera voxelCam_;
    // Master ON/OFF for the whole CRT effect stack (the button at the top of
    // the CRT Settings window). When off, every pipeline presents its raw
    // framebuffer — the colour demod still runs, only the CRT glass is
    // bypassed. Persisted under `crt_effects_enabled`.
    bool         crtEffectsEnabled = true;
    bool         monitorArtworkEnabled = true;
    pom2::RetroArtwork retroArtwork_;
    pom2::DriveRackFilePicker driveRackFilePicker_;
    pom2::SessionFilePicker sessionFilePicker_;
    pom2::QuickSlots quickSlots_;   // runQuickSlot (MainWindow_SessionFiles.cpp)
    bool quickSlotSwallowChar_ = false;   // onKey/onChar: Windows Ctrl+Alt+digit also types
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

    // Presentation aspect (Phase 6). The Apple II's 280×192 active area was
    // shown on a 4:3 CRT → its pixels are NOT square.
    //   Square   — 1:1 logical pixels (the crisp emulator default)
    //   Crt43    — the raster's 4:3 monitor shape
    //   Integer  — Square snapped to an integer multiple (no scaling shimmer)
    //   Measured — the window a correctly adjusted monitor shows, which is
    //              none of the other three. [B] Sather, *Understanding the
    //              Apple II* ch. 8 COMPUTES it from line/field timing (no
    //              ruler): 1.225:1 on NTSC; [E] ~1.507 on PAL is POM2's own
    //              derivation by the same method. The Apple fills only part of the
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
    };
    ImGuiID    dockspaceId_        = 0;
    DockLayout pendingDockLayout_  = DockLayout::Reset;
    bool       dockLayoutRequested_= false;
    /// True once a layout has been seeded into `imgui.ini` (persisted as
    /// `ui_dock_seeded`). Without it, every launch would rebuild the default
    /// layout and throw away whatever the user had docked.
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
    // One table (PanelCatalog.h) + one binding list (MainWindow_Panels.cpp),
    // and the menus / palette / palette dispatch / settings round-trip are
    // all derived from it. They used to be six hand-kept lists.
    /// A panel's visibility. This is `PanelRegistry`'s storage, not a member
    /// of this class: the 38 `bool showXxx` fields that used to sit below —
    /// scattered across 500 lines of header, each one also needing a row in
    /// the load list, the save list, the palette list, the palette's dispatch,
    /// its menu, and the WASM chrome-light block — are one array now, reached
    /// by a name the compiler checks against the catalog.
    bool& show(pom2::PanelId id) { return panels_.visible(id); }
    bool  show(pom2::PanelId id) const { return panels_.visible(id); }

    /// Attach every panel's runtime bits — availability, dynamic label, and
    /// how it draws. Called once, before settings are read.
    void registerPanels();
    /// Attach each panel's draw call. Split from registerPanels() because it
    /// is a different question: that one says what a panel IS right now, this
    /// one says how it paints.
    void registerPanelDraws();
    /// One menu row for `id`: label (dynamic when the panel carries a slot),
    /// shortcut, tooltip, greyed when its card is not plugged.
    void panelMenuItem(pom2::PanelId id, const char* menuLabel = nullptr);
    /// Draw every visible panel. Was ~43 `if (showXxx) renderXxxWindow()`
    /// calls whose order was the order somebody happened to add them in.
    void renderPanels(float deltaSeconds);
    /// Every panel of one menu group, in catalog order.
    void panelMenuGroup(pom2::PanelGroup group);
    /// Feed every panel to the command palette. A callback rather than the
    /// palette's own Command type so MainWindow.h keeps its forward
    /// declaration of CommandPalette_ImGui; the shape matches the `add`
    /// lambda renderCommandPalette already uses for every other command.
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
    /// Execute a palette command by id. Single dispatch point — the
    /// palette itself has no idea what any command does.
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
    /// where a restored layout's ImGui settings may be loaded.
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
    // `dpiScale_` is the monitor content scale supplied by main(); the
    // effective geometry scale is uiScale_ × dpiScale_. Changing any of the
    // three calls `applyUiTheme()`, which rebuilds the style from scratch —
    // ScaleAllSizes is cumulative, so incremental re-application would
    // compound (see Pom2Theme.h).
    pom2::UiAccent uiAccent_ = pom2::UiAccent::Amber;
    float          uiScale_  = 1.0f;
    float          dpiScale_ = 1.0f;
    void applyUiTheme();

    // Host caps-lock lock state (status-bar badge). Latched from GLFW
    // modifier bits, so it is only known once the user has pressed a key —
    // a session that never touches the keyboard shows no badge even if
    // caps-lock happens to be on. Acceptable: the badge exists to explain
    // unexpected uppercase, which requires typing in the first place.
    bool hostCapsLock_ = false;
    // Default desktop: screen above the machine keyboard on the left;
    // Drives, Disk Library and Slot Configuration tabbed on the right.
    // Per-frame 64 KB main-RAM (+ aux) snapshots: the Paint / sprite editors'
    // and the Page Monitor's read source, refilled by each before it draws.
    std::vector<uint8_t> hgrPaintMem_;
    std::vector<uint8_t> hgrPaintAux_;
    bool         rewindHeldPrev_  = false;   // hold-to-rewind edge tracker (F6 + toolbar)
    // Per-card disk panels (Disk II / Disk 3.5" / HDV) are off by
    // default since 2026-05-15 — the unified `Disk Library` panel
    // covers the 1-click insert+boot path for all three formats with
    // a single window. Users open the per-card panels on demand from
    // Devices menu when they need the deep state (track number, motor
    // LED, write-back checkbox, etc.).
    // Ethernet panel — Uthernet I / II status, host transport, W5100
    // socket table. One window, tabbed between whichever cards are in.
    std::unique_ptr<pom2::Uthernet_ImGui> ethernetPanel;
    // Dallas DS1216E "No-Slot Clock" diagnostics panel — pattern-matcher
    // counter + clock-readout bit counter so the user can verify ProDOS
    // walked the magic key successfully.
    // Printer panel — view spool buffer, save as .txt, clear.
    // ImageWriter II paper-tray window (rendered printout), opened on demand.
    // The feed cursor and the identity of the card it counts against now
    // live inside PrinterCoordinator — they are one invariant with the drain
    // that advances them, and keeping them here meant every source branch
    // re-stated the handover rules. See PrinterFeedCursor.h for the rules
    // themselves, which are unchanged.
    /// Whether the printer's full input buffer holds the ACK line and so
    /// blocks the guest — the real handshake. OFF by default: it is
    /// faithful (a real Apple II *did* sit there for minutes printing a
    /// Print Shop card) but an emulator that stops responding for two
    /// minutes reads as a crash, and the printout builds up at the same
    /// speed either way. Opt in from the ImageWriter panel.
    bool         printerBackPressure = false;
    // Pending path the user has typed into the "Save spool as…" text box.
    // Auto-suggested with a timestamped filename under the per-user printouts
    // first open; reused across save clicks within the same session.
    std::string  printerSavePath;
    // Last save outcome — shown under the Save button, persists until the
    // user saves again or closes the panel. Empty = nothing saved yet.
    std::string  printerLastSaveStatus;
    // Mockingboard live state panel — shows VIA T1 / IFR / IER and the
    // two AY-3-8910 register banks. Primary use: diagnose silent
    // IRQ-driven music drivers (Ultima IV, Nox Archaist) by seeing
    // whether the music handler is actually writing AY registers.
    // Phasor live state panel — same layout as Mockingboard but
    // widened to 4 AY-3-8913 banks, with a mode banner (MB / Phasor /
    // EchoPlus) and clockScale at the top.
    // Echo+ panel — single SSI263 register dump + current phoneme +
    // A/!R + duration countdown.
    // Audio mixer — master + per-channel sliders/mute (Speaker, Cassette,
    // Mockingboard, Disk 5.25", Disk 3.5"). Replaces the volume sliders
    // that used to live in the Status panel. Persisted as `show_mixer`.
    // Mouse Inspector — live readout of host cursor position, Apple II
    // Screen widget rect, MouseCard 8-bit counter + sub-pixel accumulator,
    // AppleWin HLE firmware state (iX/iY/clamps/mode), and the firmware
    // screen holes. Off by default; toggled from Panels menu; persisted as
    // `show_mouse_inspector`. Helper for future cursor-alignment tuning.
    // Optional CSV log path for the Mouse Inspector. Empty = not logging.
    // `mouseInspectorLogStream` is opened when logging starts and closed
    // when it stops; flushed after every row so a crash mid-tune still
    // leaves a usable trace on disk.
    std::string  mouseInspectorLogPath;
    std::unique_ptr<std::ofstream> mouseInspectorLogStream;
    double       mouseInspectorLastLogTime = 0.0;
    // Slot Configuration: per-slot card assignment (built-ins greyed out).
    // Staged — edits take effect on Apply, which restarts the machine.
    // Persisted as `show_slot_config`. Visible by default: one of the three
    // tabs the default dock layout seeds right of the screen.
    // Internal disks + mountable ports of the plugged storage cards. Split
    // out of Slot Configuration 2026-07-28: the two ran opposite interaction
    // models in one window (staged vs immediate), which is exactly the
    // confusion the 2026-07-27 pass papered over with banners. Persisted as
    // `show_media_panel`; Devices → Internal Disks & Media.
    // ROM Status: every dump POM2 probes, present/missing, with what breaks
    // without it. POM2 ships no ROMs, so this is the first place to look
    // when a profile boots the wrong firmware or a card won't plug.
    // Persisted as `show_rom_status`; Help → ROM Status.
    std::unique_ptr<pom2::RomStatus_ImGui> romStatusPanel;
    // Abstraction Levels: which subsystems POM2 emulates as silicon (LLE) and
    // which as a service (HLE), which level is running RIGHT NOW (a missing
    // dump degrades several of them silently), and the four boundaries the
    // user can move. Companion to docs/lle_vs_hle.md.
    // Persisted as `show_abstraction`; Help → Abstraction Levels.
    std::unique_ptr<pom2::AbstractionLevels_ImGui> abstractionPanel;
    // BMOW Floppy Emu panel. Off by default; Devices → Floppy Emu.
    // Persisted as `show_floppy_emu`. `floppyEmuFavActive_` tracks the
    // Favorites-vs-File-Explorer toggle; `floppyEmuStatus` is the last
    // mount/eject/mode message shown under the OLED.
    bool         floppyEmuFavActive_ = false;
    std::string  floppyEmuStatus;
    // Unified disk browser (3-tab panel: 5.25/3.5/HDV). On by default
    // since 2026-05-15 — replaces the per-card library lists as the
    // primary way to browse + mount images. Toggled from File menu.
    // Persisted as `show_disk_library`.
    // Initialised in the constructor body from SuperSerialCard::kDefaultPort
    // so we don't have to drag SuperSerialCard.h into this header.
    int          sscPortInput       = 0;

    // ── AI Control server (HTTP/1.1 on 127.0.0.1) ────────────────────────
    // Lifetime owned here; attach()'d after EmulationController is wired,
    // start()'d if the persisted setting was on at last shutdown. Exposed
    // via the Hardware menu's AI Control panel.
    std::unique_ptr<pom2::AiControlServer> aiServer;
    // Initialised in the constructor body from AiControlServer::kDefaultPort
    // for the same reason as sscPortInput above.
    int          aiPortInput   = 0;
    std::string  aiTokenInput;
    /// `$POM2_AI_CONTROL_TOKEN` when `--ai-control` used it. It outranks the
    /// panel's field, which then shows that instead of offering an edit that
    /// would silently replace the secret (bug hunt 2026-09-17).
    std::string  aiEnvToken_;
    /// True when the ONLY thing that started the AI server this session was
    /// `--ai-control`. A boot flag is a per-run request, not a saved opt-in;
    /// see persistSession.
    bool         aiControlFromCliOnly_ = false;

    // Auto-turbo while the Disk II motor is spinning. Real Apple II boot
    // takes 10-15 s at 1 MHz; bumping to ~60 MHz emulated for the duration
    // of the read drops it to <1 s. Off by default — preserves authentic
    // speed and the floppy mechanical sounds (the turbo collapses
    // wall-clock to zero, which mutes the seek/spindle audio).
    bool        diskTurboWhileMotor = false;
    // Speed to restore when turbo disengages. NTSC 1× at construction;
    // applyProfile re-seeds it with the profile's defaultCyclesPerFrame
    // (20280 PAL) so the restore never underclocks.
    int         diskSavedCyclesPerFrame = POM2_TIMING_NTSC.cyclesPerFrame;
    bool        diskTurboActive = false;

    // ProDOS hard disk / HDV state. The default mounted image is whatever
    // the constructor finds first under hdv/ (alphabetical) — no auto-boot.
    // Mount-dialog state lives in `hdvPanel`.
    std::string hdvPath;
    std::string hdvStatus;
    /// FujiNet: last link error / info line, and the cached serial-device
    /// list (scanning /dev or the registry every frame would be silly, and
    /// the list only changes when hardware is plugged in).
    /// Helper program the user configured (empty = auto-detect), and what
    /// auto-detection last resolved it to.
    /// Threshold / inversion for Machine ▸ Print screen. Auto-invert by
    /// default, so a text screen prints black-on-white instead of flooding
    /// the sheet.
    pom2::ScreenDumpOptions printerDumpOptions_;
    /// How many sheets the printer had ejected when the archiver last ran.
    /// Compared against ImageWriter's MONOTONIC eject counter — the page
    /// stack itself is capped at 32 and reused, so counting entries there
    /// would miss pages pushed out of it between two frames.
    uint64_t printerArchivedSheets_ = 0;

    // Cassette load/save dialog state moved to CassetteDeck_ImGui.
    std::string tapeStatusMessage;
    double      tapeStatusUntil = 0.0;
    double      lastFrameTime   = 0.0;
    double      toolbarClockPeakHz_ = 0.0;     ///< the toolbar's clock label, held (MainWindow.cpp)
    double      toolbarClockPeakUntil_ = 0.0;
    pom2::SystemProfile toolbarClockProfile_ = pom2::SystemProfile::AppleIIPlus;
    bool        toolbarClockKept_ = false;   ///< the label stays once shown on this machine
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
    /// The previous frame's `screenHovered_`. renderFrame clears the live
    /// flag BEFORE the game-port poll and renderScreenWindow sets it again
    /// AFTER, so the poll must read this copy — reading `screenHovered_`
    /// there always saw false, and INPUT-003's left/right = PB0/PB1 never
    /// pressed anything.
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
    // Latched when any panel sets `insertDialogOpen` true; cleared when
    // the popup closes. Lets the popup survive panel pointer churn (rare
    // profile-switch races).
    int         diskDialogTargetSlot = -1;

    // Boot-time ROM probing.
    std::string romPath = "roms/apple2.rom";
    std::string charRomPath = "roms/apple2_char.rom";
    std::string romStatus = "no ROM loaded";

    // User-selected character-generator ROM locale. ProfileDefault means
    // "use the active profile's charRomProbeOrder"; anything else
    // overrides and bypasses the probe. Persisted as `char_rom_locale`
    // so the user's choice survives restarts and applies even before
    // the toolbar shows up. Default-initialised in the constructor
    // (header stays light — forward-declared enum can't be initialised
    // inline).
    pom2::CharRomLocale charRomLocale;

    // Active system profile. Tracked separately so the Presets menu can
    // mark the live entry with a checkmark and the title bar reflects
    // it. Initialised in the constructor body to AppleIIPlus (default
    // for II+ probe); user-driven Presets menu clicks + CLI --preset go
    // through `applyProfile()` which keeps this in sync.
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
    /// Media panel path-buffer seed generation. renderMediaPanel keeps its
    /// InputText buffers in function-local statics primed once from the live
    /// cards; bumping this on every slot rebuild (applyProfile /
    /// restartEmulationFromSettings) forces a re-prime, so the panel never
    /// shows — one Mount click from inserting — the previous topology's
    /// paths against a rebuilt card.
    uint32_t mediaPanelSeedGen_ = 0;
    /// Staged Chat Mauve model (Slot Config): seeded with the slot draft,
    /// counted as a pending change, persisted as `chatmauve_variant` on
    /// Apply. //c-class connectors take only the Adaptateur IIc and never
    /// stage it.
    std::string chatMauveVariantDraft_;
    /// Staged RamWorks aux size, -1 = nothing staged. The picker used to
    /// write the setting and cold-boot the machine the instant you chose a
    /// size — the ONE immediate control in a window whose contract is that
    /// nothing happens until Apply, sitting directly above an Apply button
    /// that did not even count it.
    int         ramWorksDraft_ = -1;
    std::array<std::optional<std::string>, 2> videotermRomDraft_{};

    bool showAbout = false;
    // Welcome / Quick Start panel. Opened from Help → Welcome, and
    // auto-opened on first launch when no main ROM was found so a
    // newcomer sees where to drop firmware/disks instead of a bare
    // "NO ROM" screen. `romLoaded_` mirrors the last ROM-load result so
    // the screen and Welcome panel can show firmware recovery actions.
    bool romLoaded_       = false;
    // Apple ][+ photo shown in the About dialog. Loaded lazily on first
    // open via stb_image; texture freed in ~MainWindow. `tried_` blocks
    // repeated reload attempts if the file is missing.
    unsigned aboutImageTex_ = 0;
    int      aboutImageW_   = 0;
    int      aboutImageH_   = 0;
    bool     aboutImageTried_ = false;
    // The Thank you window's pictures (French Touch's logo, the Apple II
    // logo, the photos and the projects' logos: ThanksPictures.h), loaded
    // as the credits roll over them; freed in ~MainWindow.
    std::unique_ptr<pom2::ThanksPictures> thanksPictures_;

    // Clickable keyboard with the machine's photo and measured hotspot table.
    // Lazy-loaded per skin, like the About photo, and
    // the texture is freed in the same place. Persisted as `show_keyboard`;
    // Devices → Apple Keyboard.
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
    /// Was the keyboard window open last frame? The close-time latch release
    /// is edge-triggered on this: `keyboardPanel` is never destroyed once
    /// built, so a "release on close" that ran every frame the window is shut
    /// would keep firing for the rest of the session.
    bool         kbPanelWasOpen_ = false;

    // ── Open-Apple / Solid-Apple: TWO independent sources ────────────────
    // $C061/$C062 bit 7 is one wire, but POM2 has two things pressing it —
    // the host's Left/Right Alt (onKey) and the on-screen keyboard's latches
    // (renderKeyboardPanel). The two halves are held apart and OR'd at the
    // point of use so neither writer can release the other; the rules, and
    // the regression they pin, are in `AppleKeyLatch.h`.
    pom2::AppleKeyLatch appleKeys_;
    pom2::keychord::ShiftedChars shiftedChars_;   // the layout's Shift+key, for OA chords
    /// Memo for the 3.5" panel's "Convert to writable .po" target name, one
    /// entry per drive: `convertSrc_` is the mounted WOZ path the answer was
    /// computed for, `convertDst_` the free `.po` name it resolved to.
    /// `freePoNameFor` stats the filesystem, and the panel re-snapshots every
    /// frame, so the result is cached and recomputed only when the medium
    /// changes. Display only — `convertWoz35ToPo` re-resolves the name at
    /// conversion time, so a stale memo can never misdirect a write.
    std::string  convertSrc_[3];
    std::string  convertDst_[3];

    // Kiosk mode (set by `--kiosk`): render() draws only the Apple II
    // screen, full-viewport, with no menu bar / toolbar / panels.
    bool kiosk_ = false;
    /// True when the SESSION was launched with `--kiosk`. Such a session
    /// stays settings-read-only for its whole life even if the user
    /// toggles to the windowed GUI to look around: the README promises a
    /// kiosk run "can't disturb your desktop setup", and that promise is
    /// about the session, not the current window state.
    bool launchedInKiosk_ = false;
    // Windowed geometry saved when entering kiosk, restored on exit.
    // -1 width = "nothing saved yet" (started in kiosk from the CLI).
    int  savedWinX_ = 0, savedWinY_ = 0, savedWinW_ = -1, savedWinH_ = 0;
    bool savedWinMaximized_ = false;
    /// Persist the current windowed geometry into Settings (`window_x/y/w/h`,
    /// `window_maximized`) and restore it back into the members. Without
    /// this the geometry lived only in memory, so there was nothing to
    /// restore after a quit-from-kiosk, and a `--kiosk` launch that toggled
    /// to the GUI fell back to a hard-coded default size.
    void saveWindowGeometryToSettings();
    bool loadWindowGeometryFromSettings();

public:
    /// Measure the live window and fold it into Settings. MUST be called
    /// while GLFW is still initialised: main() calls it just before it
    /// destroys the MainWindow and tears GLFW down (since 2026-09-06 the
    /// window object is heap-owned and reset BEFORE glfwTerminate(), so its
    /// destructor still has a GL context; the geometry capture stays an
    /// explicit call so the order is visible in one place). After
    /// glfwTerminate() every glfwGetWindow* call is a no-op that zeroes its
    /// out-params.
    /// No-op in kiosk (the live geometry is full-screen) and when the
    /// session is settings-read-only.
    void captureWindowGeometryNow();
    const auto& configProfileRestart() const { return configProfileRestart_; }

private:

    // ── Kiosk in-game menu (gamepad-driven, keyboard-free) ──────────────
    // An overlay exclusive to kiosk mode. Two entry points:
    //   • START (or F1) → the two-zone Start menu: a GAMES list (the disk
    //     images next to the booted disk + any extra ROM folders) and an
    //     ACTIONS column (Restart / Keyboard / ROM folders / Quit). LEFT/
    //     RIGHT swaps focus between the two zones, UP/DOWN moves within the
    //     focused zone, FIRE validates it. The machine is PAUSED while this
    //     is up (like inserting a disk on a real machine at rest).
    //   • SELECT (or K) → the Keyboard band: a 2D grid of Apple II keys sent
    //     live to the running game (NOT paused) via Memory::queueKey.
    // From the Start menu, "ROM folders" opens a gamepad directory browser
    // to add/remove extra scan folders (persisted outside state.cfg so the
    // kiosk's read-only main config is never touched).
    enum class KioskPage { List, Keys, Quit, Browse, RomDirs };
    enum class KioskZone { Games, Actions };
    static constexpr int kKioskActionCount = 5;   // Restart/Keyboard/ROMs/ExitKiosk/Quit

    bool        kioskMenuOpen_  = false;
    KioskPage   kioskPage_      = KioskPage::List;
    KioskZone   kioskZone_      = KioskZone::Games;
    int         kioskActSel_    = 0;                // 0..kKioskActionCount-1
    int         kioskKeySel_    = 0;                // key-grid cell
    int         kioskRomDirSel_ = 0;                // ROM-folders page cursor
    int         kioskBrowseSel_ = 0;                // directory-browser cursor

    std::vector<std::string> kioskDiskPaths_;   // absolute image paths (games)
    std::vector<std::string> kioskDiskLabels_;  // display file names
    int                      kioskDiskSel_ = 0;
    std::string              kioskStatus_;      // last mount / info line
    std::string kioskMountedPath_, kioskBootPath_; int kioskBootSlot_ = 0;   // ● mark; what RESTART boots, 0 = the Disk II

    std::vector<std::string> kioskRomDirs_;     // extra scan folders (persisted)
    bool                     kioskRomDirsLoaded_ = false;  // lazy-load guard

    // Directory browser scratch (populated while KioskPage::Browse is up).
    std::string              kioskBrowseDir_;
    std::vector<std::string> kioskBrowseSubdirs_;
    std::vector<std::string> kioskBrowseShortcutPaths_;
    std::vector<std::string> kioskBrowseShortcutLabels_;

    // Temporal auto-repeat for held navigation (see JoystickInput::UiNav).
    bool   kioskNavHeld_ = false;
    double kioskNavNextT_ = 0.0;   // ImGui::GetTime() of next allowed step
    // Whether we actively parked the worker (Mode::Stopped) for the menu, so
    // we only resume (Mode::Running) a machine we paused ourselves.
    bool   kioskPausedByMenu_ = false;
    /// Was the machine already stopped when the menu "paused" it? If so,
    /// closing the menu must NOT resume — that pause belongs to the user.
    bool   kioskPauseWasAlreadyStopped_ = false;
    // Menu → game input isolation across the close (see
    // pollJoystickAndPushToMemory): the poll samples kioskMenuOpen_ a frame
    // behind updateKioskMenu, and Circle/Cross double as menu B/A and Apple
    // PB0/PB1 — swallow the shared buttons until the pad is fully released.
    bool   kioskMenuWasOpen_ = false;
    bool   kioskSwallowPad_  = false;

    // One-shot dedup for the "pad bound / gamepad-mapped" diagnostic log.
    int  loggedJoyHost_    = -2;   // -2 = never logged
    bool loggedJoyGamepad_ = false;

    // In-game D-pad → Apple II arrow-key auto-repeat (IIe-style: fire on press,
    // then repeat while held). Index 0..3 = up/down/left/right.
    bool   padArrowHeld_[4]  = { false, false, false, false };
    double padArrowNextT_[4] = { 0.0, 0.0, 0.0, 0.0 };

    /// Poll gamepad/keyboard and drive the whole kiosk menu state machine
    /// (open/close, page/zone navigation, activation). Once per frame in
    /// kiosk mode. Also keeps the pause state in sync with the active page.
    void updateKioskMenu();
    /// Draw the active kiosk page (list / keyboard / quit / browse / romdirs)
    /// when the menu is open.
    void renderKioskMenu();

    /// Open the Start menu on the GAMES zone and rescan the disk list.
    void openKioskStartMenu();
    /// (Re)build kioskDiskPaths_ from the booted disk's folder + extra ROM
    /// folders, sorted by name-proximity to the mounted disk. Also called on
    /// the RomDirs → List transition so folder edits show up immediately.
    /// No-op-safe with no Disk II / no folder.
    void kioskRescanDisks();
    /// Swap the highlighted disk into the boot Disk II drive without reboot.
    void kioskMountSelected();
    /// Validate the focused zone's item (mount a disk, or run an action).
    void kioskActivateFocused();
    /// Send the highlighted key-grid cell to the running machine (live).
    void kioskInjectSelectedKey();
    /// The Disk II card the kiosk selector targets: slot 6 if present, else
    /// the primary card. nullptr when the config has no Disk II at all.
    DiskIICard* kioskBootDiskCard();

    // Pause helper: park (Mode::Stopped) / resume (Mode::Running) the worker
    // only when we're the one that paused it. `want==true` → paused.
    void kioskSetPaused(bool want);

    // ── ROM-folders manager + directory browser helpers ────────────────
    void kioskScanBrowse(const std::string& dir);     // fill subdirs for `dir`
    void kioskComputeShortcuts();                      // /, Home, mounts
    void kioskLoadRomDirs();                            // read persisted list
    void kioskSaveRomDirs();                            // write persisted list

    // Slot of the HDV card auto-plugged by ensureHdvCardForBoot for a CLI
    // `POM2 <image.hdv>` boot (-1 = none). Session-local: NOT persisted, so
    // ~MainWindow must skip writing slot_N_card / hdv_path for this slot.

    // Same contract for the SmartPort card auto-plugged by the Floppy Emu
    // panel's ensureSmartPort (-1 = none): session-local, never persisted.
    // Both auto-provision markers live in `storageCoordinator_` now: the
    // settings-persistence exclusion that consumes them is its code, and two
    // copies of "which slot did we conjure for this boot" drift.

#ifdef __EMSCRIPTEN__
    std::string browserResetBootImage_;
#endif

    // ── Mouse Card host-input plumbing (Phase 5) ─────────────────────
    // Apple II Screen widget rect, window-relative. Updated every
    // frame by `renderScreenWindow()` so the GLFW cursor-pos callback
    // (which fires async to the render loop) can map a host position
    // onto Apple pixels. Geometry only — see `screenHovered_` for who
    // *owns* the pointer.
    ImVec2 screenRectMin{ 0, 0 };
    ImVec2 screenRectMax{ 0, 0 };
    // ImGui's z-order aware verdict on the screen widget, captured next
    // to the Image in `renderScreenWindow()` and cleared at the top of
    // every `render()` so a collapsed / hidden / never-drawn screen
    // window cannot leave a stale `true` behind.
    //
    // This — not the rect — is what `mouseGrabContext()` feeds to
    // `mousegrab::Context::screenHovered`. A rect containment test cannot
    // see an open dropdown, popup or docked panel drawn over the screen:
    // they all sit inside the rect, so clicks aimed at them were reaching
    // the guest *and* arming the click-to-grab capture underneath.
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
    // IPT_MOUSE_X/Y (0..0xFF wrapping). The MCU firmware computes
    // deltas with 8-bit subtraction.
    uint8_t mouseAppleX = 0;
    uint8_t mouseAppleY = 0;
    // Last GLFW cursor position; used to compute per-frame deltas.
    double  lastMouseHostX = 0;
    double  lastMouseHostY = 0;
    bool    mouseInited    = false;
    bool    mouseButtonHeld = false;
    // Title-bar-only drag state for the Apple II Screen window. The
    // window is opened with `ImGuiWindowFlags_NoMove` so ImGui never
    // starts a window-move from the content area (clicks pass through
    // to the Mouse Card). When the user mouses-down on the title bar
    // we latch this flag and apply `io.MouseDelta` to the window pos
    // ourselves until the button is released.
    bool    screenDraggingByTitleBar = false;
    // Sub-tick accumulator: dx host pixels × (display.width()/widget_w)
    // = Apple-coord delta. We'd lose fractional motion if we truncated
    // each event, so carry the remainder across calls. Per-event delta
    // is clamped to ±127 (MCU's 8-bit signed wrap range) BEFORE we
    // subtract from the accumulator, so >127-tick events keep their
    // residual for the next event.
    double  mouseSubAppleX = 0.0;
    double  mouseSubAppleY = 0.0;

    // ── Host-pointer capture ("mouse grab") ───────────────────────────
    // Policy in `MouseGrab.h`; this is the runtime state it reads. Like
    // kiosk, a grab is a pure host-side mode: the machine never sees it, so
    // nothing about it is snapshotted. There is no click-to-grab preference
    // any more — a left click never captures, so the setting it used to
    // gate (`mouse_click_to_grab`) could no longer change anything, and a
    // preference that does nothing is worse than no preference. Stale keys
    // left in an existing state.cfg are simply never read.
    bool mouseGrabbed_ = false;
    /// `lastFrameTime` deadline for the status bar's spelled-out "how to
    /// get out" hint beside the GRAB chip. Nothing is drawn over the
    /// emulated screen any more.
    double mouseGrabHintUntil_ = 0.0;

    /// Screen-overlay captions for the capture contract ("click to capture"
    /// / "Ctrl+Alt+G to release"). Called from `drawScreenImage`, so both
    /// the windowed and the kiosk path get them.

    /// Snapshot the host/UI state the grab policy decides on (card plugged,
    /// captured, cursor-in-screen-rect, voxel view, preference). Uses
    /// `lastMouseHostX/Y` + `screenRectMin/Max`, both refreshed before any
    /// caller needs them (cursor callback / previous frame's render).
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
    /// re-entering it deadlocks, and two of the three callers already hold it
    /// — `applyProfile()` over its steps 5-7 and the slot-config rebuild
    /// (both in `MainWindow_Slots.cpp`). The third, the MainWindow
    /// constructor, takes one for the call; the worker has not started there,
    /// so it is free.
    ///
    /// That contract used to live in a comment which said the opposite
    /// ("never under stateMutex"), so anyone adding the "missing" lock here
    /// would have deadlocked the profile switch on the spot. It is a
    /// parameter now: the only way to call this is to already hold the lock.
    void plugSlotsFromSettings(const pom2::StateAccess& st);

    /// The body of `plugFujiNetFromCli`, on the same caller-owns-the-lock
    /// contract, so it can also run from inside `plugSlotsFromSettings()`.
    ///
    /// `startNow` false plugs the card with its transport CLOSED, for the
    /// callers that hold the machine lock: opening a TCP listener or a serial
    /// tty is a blocking syscall and `stateMutex` must never be held across
    /// one. They queue the slot and call `startDeferredFujiNetLinks()`.
    bool plugFujiNetUnlocked(const pom2::StateAccess& st,
                             int slot, bool serial,
                             const std::string& serialDevice, int tcpPort,
                             std::string& errOut, bool startNow = true);

    /// Open the transports of every FujiNet card `plugSlotsFromSettings`
    /// plugged with `startNow = false`. Runs with NO lock held and with the
    /// CPU worker stopped — which is true of all four of its callers (the
    /// constructor, `applyProfile`, the Slot Config rebuild and the CLI
    /// plug), and is what makes touching the card outside the lock safe.
    /// Returns false when a link refused to open; `errOut`, when given,
    /// receives the first reason (the CLI turns it into an error, the rebuild
    /// paths only log it).
    bool startDeferredFujiNetLinks(std::string* errOut = nullptr);

    /// Join FujiNet link workers and SSC telnet listeners with stateMutex
    /// released. `SlotRebuildCoordinator::stopHostWorkers` runs this before
    /// `beginLocked` destroys the cards; a destructor join under the lock
    /// freezes the window (hunt #21 leftover).
    void stopSlotNetworkWorkers();

    /// Slots whose FujiNet card is plugged but whose link has not been opened
    /// yet. Drained by `startDeferredFujiNetLinks()`.
    std::vector<int> pendingFujiNetSlots_;

    /// Start the telnet listener of every SSC `plugSlotsFromSettings` plugged
    /// with a saved "listening" state. Same contract as
    /// `startDeferredFujiNetLinks`: no lock held, CPU worker stopped. A bind
    /// failure is logged; the card stays usable with nothing on the far end,
    /// exactly as when the socket was bound under the lock.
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
    // by the slot cards the SlotBus destroys on every profile switch / Slot
    // Config "Apply". Teardown therefore has to unregister EVERY source that
    // was ever registered, and driving that off the named `*Card` aliases is
    // wrong: two Mockingboard variants (catalog keys "mockingboard" and
    // "mockingboard_c") are distinct types to the uniqueness rule, so both
    // can be plugged and the single alias only remembers the last one — the
    // first card's source survived teardown and the audio thread called
    // through freed memory. This vector is the inventory instead.
    /// Add `src` to the audio device and remember it for teardown. No-op on
    /// a null source or when the audio device is unavailable.
    void registerAudioSource(AudioSource* src);
    /// Remove every source added via registerAudioSource(). MUST run before
    /// `slotBus().clear()` destroys the owning cards.
    void unregisterAllAudioSources();
    // The registration inventory moved into `audioCoordinator_`: it is one
    // invariant with the add/remove calls that maintain it, and teardown must
    // drive off it rather than off the card aliases (a card can be destroyed
    // while still registered).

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
    /// The active HDV-class block device for the HDV Library / turbo / eject —
    /// prefers the MAME-faithful CffaCard when plugged, else the synthetic
    /// ProDOSHardDiskCard. nullptr when neither is present.
    /// NOTE: this is the *primary* (single-target) accessor kept for the
    /// legacy menu/library paths; for anything that must touch EVERY block
    /// card (eject-all, auto-turbo, Internal Disks & Media) enumerate via
    /// `blockCards()` so a second block card isn't silently ignored.
    pom2::ProDOSBlockCard* hdvDevice() const;
    /// Enumerate ALL plugged ProDOS block-device cards (synthetic HDV +
    /// MAME-faithful CFFA), sorted by slot ascending, by walking the
    /// SlotBus. The bus — not our raw `*Card` pointers — is the source of
    /// truth, so this stays correct when several block cards coexist.
    std::vector<pom2::ProDOSBlockCard*> blockCards() const;
    /// Enumerate ALL plugged SmartPort (Liron-class) slot cards, sorted by
    /// slot ascending. Same rationale as `blockCards()`.
    std::vector<pom2::SmartPortCard*> smartPortCards() const;

    /// Live storage topology, resolved from the SlotBus on demand instead of
    /// held as aliases. Same UI-thread-confined topology-read contract as
    /// `blockCards()` above: every writer runs on this thread. Per-card STATE
    /// still goes through `storageCoordinator_`, which takes the machine lock.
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
    void renderStatusBar();
    void renderScreenWindow();
    void activateFujiNetConfigHost(int row);
    /// Draw the Apple II framebuffer texture into the current ImGui
    /// window's content region, scaled + centred (letterboxed) to preserve
    /// the 4:3 aspect. Shared by the normal screen window and the kiosk
    /// full-viewport path. Updates screenRectMin/Max for Mouse Card routing.
    void drawScreenImage();
    /// Kiosk render path: a single borderless full-viewport window showing
    /// only the screen. No menu bar / toolbar / panels.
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
    void openRomSetup(bool download);
    /// A ROM download has ended: start the machine when none runs
    /// (pom2::romDownloadEnd). Polled every frame by renderRomDownloadOffer.
    void finishRomDownload();
    /// The ROM Status panel, built on first use with its rescan listener
    /// (romsMayHaveChanged) attached — the two places that create it.
    pom2::RomStatus_ImGui& ensureRomStatusPanel();
    /// A dump may have arrived (import, drop, download, Rescan): re-read what
    /// is otherwise looked for once at start-up — the SSI 263 parameter ROM,
    /// taken live (AudioCoordinator::refreshSsi263Voice).
    void romsMayHaveChanged();
    bool romOfferChecked_ = false;
    bool romOfferPending_ = false;   ///< asked, not answered yet (PersistentModal.h)
    int  romOfferMissing_ = 0;
    bool romPanelForDownload_ = false;   ///< openRomSetup opened ROM Status for a download
    void renderPasteFileDialog();
    bool sessionMachineActive_ = false;
    int  cliSpeedBudget_ = 0;           ///< noteCliSpeedOverride; 0 = none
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
    void renderDiskContents();
    void renderDiskFileDialog();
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
    /// A disk the user tried to insert was refused. Shown in a dialog in the
    /// middle of the screen until OK — a few seconds of status-bar text was
    /// easy to miss, and said what failed without saying why.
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
    void renderMockingboardPanelWindow();
    void renderPhasorPanelWindow();
    void renderEchoPlusPanelWindow();
    void renderSscPanelWindow();
    void renderEthernetPanelWindow();
    void renderPrinterPanelWindow();
    void renderImageWriterWindow();
    /// Stream new bytes from the plugged printer interface card into the
    /// host-side ImageWriter. Called once per frame from the render loop.
    void pumpImageWriter();
    void pumpMidiOut();
    void renderMidiSection();
    std::string midiPortSetting();
    void saveMidiTakeAtQuit(); void saveAudioTakesAtQuit();   ///< at quit, after the CPU worker stopped
    // Music and audio capture (MainWindow_Recording.cpp, AUDIO-013).
    void pumpRecording();
    void renderRecordingSection();
    /// The LaserWriter's PostScript path: spool, render off-thread, adopt.
    void pumpPostScript(const std::vector<uint8_t>& fresh);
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
    /// File ▸ Open disk from URL (MainWindow_OpenUrl.cpp): the download runs
    /// on its own thread; the frame loop boots the image when it lands.
    struct UrlFetch {
        std::thread t;
        std::atomic<bool> done{false}, abort{false};
        std::string url, localPath, error;
        ~UrlFetch() { abort = true; if (t.joinable()) t.join(); }
    };
    std::unique_ptr<UrlFetch> urlFetch_;
    bool openUrlRequested_ = false;
    char urlInput_[512] = {};
    void renderOpenUrlPopup();
    /// File ▸ Save BASIC listing (MainWindow_BasicListing.cpp).
    void saveBasicListing();
    std::string basicListingStatus_;
    /// Apple //e keyboard window: lazy-loads the photo, draws it, and turns
    /// a clicked cap into a keystroke on the emulated machine.
    void renderKeyboardPanel();
    // ── Cached, non-throwing media-directory listings ────────────────────
    /// One media folder as a file dialog needs it: the directory that was
    /// found, and the entries that matched.
    ///
    /// The four storage pickers and the tape one each walked their folder on
    /// EVERY frame — 60 recursive stat storms a second while a modal is open,
    /// over a directory that can be a network share — and did it with the
    /// THROWING std::filesystem overloads (`entry.is_regular_file()` with no
    /// error_code). A directory that goes away mid-walk, or one entry the
    /// process may not stat, then throws out of the middle of an ImGui frame
    /// with the window stack unbalanced. Both halves are fixed here, once.
    struct MediaDirEntry {
        std::string name;   ///< what the row shows (relative for a deep walk)
        std::string path;   ///< what a click mounts
    };
    struct MediaDirListing {
        std::string                dir;      ///< "" = no candidate exists
        std::vector<MediaDirEntry> entries;
        double                     stamp = -1.0e9;
    };
    /// Listing of the first existing directory in `candidates`, filtered to
    /// `extensions` (empty = every regular file), refreshed at most every
    /// `kMediaDirRescanSeconds`. `cacheKey` names the call site's cache.
    const MediaDirListing& mediaDirListing(
        const std::string& cacheKey,
        std::initializer_list<const char*> candidates,
        std::initializer_list<const char*> extensions,
        bool recursive);
    static constexpr double kMediaDirRescanSeconds = 2.0;
    std::map<std::string, MediaDirListing> mediaDirCaches_;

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
    /// rebuilds the machine. False when `fromKey` is not plugged or the
    /// rebuild was refused (the live machine is left intact either way).
    bool swapSlotCardVariant(const char* fromKey, const char* toKey);
    /// Apply staged slot settings with a cold boot, rolling back settings on refusal.
    bool applySlotChanges(std::array<std::string, 8> draft,
                          std::string chatMauveVariant, int ramWorksBanks,
                          std::array<std::optional<std::string>, 2> videotermRoms = {});

    // ── Card shortcut menus: Display ▸ Graphics card, Devices ▸ Z80 / CP/M
    // cards, and their palette rows ──────────────────────────────────────
    // Shortcuts onto the slot plan (MainWindow_CardShortcuts.cpp); the
    // policy — what is offered, which slot, when to ask — is
    // CardShortcutMenu.h, pinned by `card_shortcut_menu`.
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
    /// Palette rows: id ("gfx.…" / "z80.…"), category, label, enabled, checked.
    void forEachCardShortcutCommand(
        const std::function<void(const std::string&, const char*, const std::string&,
                                 bool, bool)>& fn);
    /// Runs a "gfx.…" / "z80.…" palette id; false for any other id.
    bool runCardShortcutCommand(const std::string& id);
    /// A click on a choice (graphics or Z80): act, or open the confirmation.
    void requestCardShortcut(const std::string& choiceId);
    void requestCardShortcutRemoval(int slot);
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
    struct CardShortcutConfirm {
        bool                 openRequested = false;
        bool                 removal = false;
        int                  removeSlot = -1;
        std::string          removeKey;     ///< The card asked about, re-checked each frame.
        pom2::CardShortcut   choice;
        pom2::CardShortcutPlan plan;
    };
    CardShortcutConfirm      cardConfirm_;
    bool                     gfxRgbRemembered_ = false;
    Apple2Display::HiResMode gfxPreRgbMode_ = Apple2Display::HiResMode::ColorCompositeOE;
    /// An Abstraction-Levels toggle whose setting the MACHINE has to take (the
    /// CCS 7710 and DAN ][ firmware levels): stage it, rebuild, and on a
    /// refusal put the key back exactly as it was and say so. The key is only
    /// saved once the rebuild took it — saving first left the next launch
    /// running a level the user was told could not be applied.
    /// `pom2::applySettingWithRebuild` (SettingRebuild.h) is the rule.
    void applyFirmwareToggle(const char* key, const char* value);
    void renderJoystickPanelWindow();
    /// Mouse Inspector — diagnostic panel for cursor-alignment tuning.
    /// Live host cursor position + Apple II Screen widget rect + Mouse
    /// Card running counter + AppleWin HLE firmware state + screen holes.
    /// Optional CSV log to `mouseInspectorLogPath` for offline review.
    void renderMouseInspectorWindow();
    void renderAudioMixerWindow();
    void updateDriveSoundBank();
    void renderNtscSettingsWindow();
    void renderVoxelSettingsWindow();
    void renderAiControlPanelWindow();
    void pollJoystickAndPushToMemory(double deltaSeconds);
    void renderAboutDialog();
    void renderWelcomePanelWindow();
    /// Lazy-loads `pic/Apple_II_plus.jpg` into `aboutImageTex_` on the
    /// first About-dialog open. Silent no-op if the asset can't be
    /// resolved via ResourcePaths (kiosk builds, missing pic/ folder).
    void ensureAboutImageLoaded();
    /// Slot Configuration panel: per-slot card assignment (built-ins greyed).
    /// STAGED — edits land on Apply, which restarts the machine.
    /// Implemented in MainWindow_Slots.cpp.
    void renderSlotConfigPanel();
    /// This machine's connector inventory (SlotConnectors.h), cached because
    /// building it allocates and the panel runs every frame. Rebuilt when the
    /// profile changes — a //c and a //e do not have the same connectors, and
    /// that is the whole point of the window.
    std::vector<pom2::ConnectorSection> connectorLayout_;
    pom2::SystemProfile                 connectorLayoutProfile_{};
    bool                                connectorLayoutValid_ = false;
    /// Internal Disks & Media panel: the internal drives plus the mountable
    /// bays of every plugged storage card. IMMEDIATE — Mount / Insert /
    /// Eject act at once. Was the right column of Slot Configuration until
    /// 2026-07-28; one window running two interaction models is what made
    /// "mount on the right, Revert on the left" read as undoable.
    void renderMediaPanel();
    // `persistMediaBay` lived here and hand-rolled the bay key scheme without
    // the coordinator's auto-provision / host-folder guards. Every caller now
    // goes through StorageCoordinator::setMediaBayType / setMediaBayWriteBack,
    // which own those rules in one place.
    /// BMOW Floppy Emu panel — OLED-style SD browser + emulation-mode select.
    /// Routes the selected image into the matching controller card
    /// (DiskIICard / SmartPortCard units) per the device's current mode.
    void renderFloppyEmuWindow();
    /// Tear down the SlotBus and re-run plugSlotsFromSettings(). Called
    /// by the Slot Configuration panel's Apply button. Stops the
    /// emulation worker around the rebuild so card destructors / new
    /// constructors don't race against a running CPU thread.
    bool restartEmulationFromSettings();

    /// The two rebuild transactions proper. `applyProfile` and
    /// `restartEmulationFromSettings` only wrap them: an exception from a ROM
    /// load, a card constructor or a remount used to escape to main(), which
    /// has no catch — a terminate with no log line — and even a caller that
    /// caught it found the coordinator stuck in Rebuilding, refusing every
    /// later Apply. The wrappers abandon the transaction instead.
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
    /// //c-class profiles, 1.0 elsewhere (native MAME Disk II samples).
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
    void saveScreenshot();

    // Eject every loaded image (Disk II, HDV, SmartPort units, 3.5").
    // Shared by the Disk Library header-row button.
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

    // Translate a GLFW key/codepoint into an ASCII byte and feed it to
    // Memory::queueKey(). Memory's strobe handling is hardware-faithful;
    // we just hand it the character.
    void injectAscii(uint8_t ascii);
};

#endif // POM2_MAIN_WINDOW_H
