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

#include "MainWindow.h"
#include "PinchZoom.h"
#include "SessionLoadQueue.h"
#include "MediaWritePolicy.h"

// Named because this file uses them DIRECTLY. All of them also arrive
// transitively through MainWindow.h today, which is precisely why they are
// listed: libstdc++ is stricter about transitive includes than libc++, so a
// header cleanup elsewhere would break the GCC build and nothing else.
#include "Apple2Display.h"
#include "CharRomCatalog.h"
#include "FujiNetCard.h"
#include "ImageWriter.h"
#include "LeChatMauve_ImGui.h"
#include "NtscPostProcessor.h"
#include "SystemProfile.h"
#include "VirtualIISoundCatalog.h"
#include "imgui.h"


// Heavy headers — pulled here so MainWindow.h can stay forward-declared.
// Touch any of these only recompiles the MainWindow_*.cpp TUs, not every
// file that includes MainWindow.h.
#include "AiControlServer.h"
#include "CassetteDeck_ImGui.h"
#include "Rewind_ImGui.h"
#include "FujiNetCardFactory.h"
#include "ImageWriter_ImGui.h"
#include "RomStatus_ImGui.h"
#include "AbstractionLevels_ImGui.h"
#include "Keyboard_ImGui.h"
#include "Disk35Controller_ImGui.h"
#include "DiskController_ImGui.h"
#include "DiskInspectorDevices.h"
#include "DiskLibrary_ImGui.h"
#include "ProgramLoad.h"
#include "EmulationController.h"
#include "HdvController_ImGui.h"
#include "JoystickInput.h"
#include "JoystickPanel_ImGui.h"
#include "Logger.h"
#include "Debugger_ImGui.h"
#include "ScreenInspector_ImGui.h"
#include "MemoryHeatmap_ImGui.h"
#include "HgrPaintEditor.h"     // portable hgrpaint/ editor (shared with POM1)
#include "PageMonitorView.h"    // Tools > Page Monitor (MainWindow_PageMonitor.cpp)
#include "textpaint/TextEditor.h"   // Tools > Text Editor (MainWindow_TextEditor.cpp)
#include "HgrSpriteEditor.h"    // portable hgrsprite/ editor (same host seam)
#include "Pom2HgrPaintHost.h"
#include "Pom2SfxHost.h"
#include "sfxbeep/SfxEditor.h"
#include "Pom2AyKeysHost.h"
#include "RealHardware_ImGui.h"   // Tools > Real hardware (MainWindow_RealHardware.cpp)
#include "aykeys/AyKeysEditor.h"
#include "MouseCoordinator.h"
#include "NetworkCoordinator.h"
#include "AudioCoordinator.h"
#include "DevicePanelCoordinator.h"
#include "SlotCardFactory.h"
#include "DebugCoordinator.h"
#include "MemoryViewerPolicy.h"
#include "SlotConfigurationCoordinator.h"
#include "SlotProvisioningCoordinator.h"
#include "SlotRebuildCoordinator.h"
#include "StorageCoordinator.h"
#include "PrinterCoordinator.h"
#include "PrinterMechanism.h"
#include "MidiOutputCoordinator.h"
#include "WavRecorder.h"
#include "CrtEffectStack.h"
#include "CrtPresets.h"
#include "CrtSettings_ImGui.h"
#include "Voxel3DRenderer.h"
#include "CffaCard.h"
#include "ProDOSHardDiskCard.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "SettingsList.h"
#include "IconsFontAwesome6.h"
#include "FloppyEmuDevice.h"
#include "FloppyEmu_ImGui.h"
#include "PrinterHistory.h"
#include "PrinterSoundDevice.h"
#include "SuperSerialCard.h"
#include "Toolbar_ImGui.h"
#include "CommandPalette_ImGui.h"
#include "UnsavedMediaNotice_ImGui.h"

#include "imgui_internal.h"   // BeginViewportSideBar (status bar)
#include "Utf8Path.h"
#include <GLFW/glfw3.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>      // EM_ASM: hide the canvas cursor (render())
#endif

#include <algorithm>
#include <initializer_list>
#include <mutex>
#include <vector>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>


namespace {

// The list-packing helpers moved to SettingsList.h when the persist half of
// this file became MainWindow_Session.cpp: both sides must agree on the
// separator, and agreement is not something two copies can promise.

} // anon namespace

MainWindow::MainWindow(bool forceIIPlus)
    // Member init order matches declaration order in MainWindow.h: the
    // controller is constructed first so memViewer can safely call
    // controller->memory() in its initialiser. Settings + AiControlServer
    // are heap-allocated for the same reason as the rest — keep their
    // headers out of MainWindow.h.
    : controller     (std::make_unique<EmulationController>()),
      display        (std::make_unique<Apple2Display>()),
      debugCoordinator_(std::make_unique<pom2::DebugCoordinator>(*controller)),
      debuggerPanel  (std::make_unique<pom2::Debugger_ImGui>()),
      screenInspector_(std::make_unique<pom2::ScreenInspector_ImGui>()),
      memHeatmap_    (std::make_unique<pom2::MemoryHeatmap_ImGui>()),
      settings       (std::make_unique<pom2::Settings>()),
      cassetteDeck   (std::make_unique<pom2::CassetteDeck_ImGui>()),
      rewindPanel_   (std::make_unique<pom2::Rewind_ImGui>()),
      // Declared above the coordinators in MainWindow.h, so initialised above
      // them here. Members are constructed in DECLARATION order whatever this
      // list says, and a list that disagrees is how an initialiser comes to
      // read a member that has not been built yet.
      disk35Panel    (std::make_unique<pom2::Disk35Controller_ImGui>()),
      diskLibrary    (std::make_unique<pom2::DiskLibrary_ImGui>()),
      cmdPalette     (std::make_unique<pom2::CommandPalette_ImGui>()),
      hdvPanel       (std::make_unique<pom2::HdvController_ImGui>()),
      smartPortPanel (std::make_unique<pom2::SmartPort_ImGui>()),
      fujiNetPanel   (std::make_unique<pom2::FujiNet_ImGui>()),
      floppyEmu      (std::make_unique<pom2::FloppyEmuDevice>()),
      floppyEmuPanel (std::make_unique<pom2::FloppyEmu_ImGui>()),
      joystickPanel  (std::make_unique<pom2::JoystickPanel_ImGui>()),
      printerSound   (std::make_unique<pom2::PrinterSoundDevice>()),
      printerHistory (std::make_unique<pom2::PrinterHistory>()),
      imageWriter    (std::make_unique<pom2::ImageWriter>()),
      imageWriterPanel(std::make_unique<pom2::ImageWriter_ImGui>()),
      chatMauvePanel (std::make_unique<pom2::LeChatMauve_ImGui>()),
      toolbar        (std::make_unique<pom2::Toolbar_ImGui>()),
      hgrPaintHost   (std::make_unique<Pom2HgrPaintHost>(controller.get())),
      hgrPaintEditor (std::make_unique<hgrpaint::HgrPaintEditor>(hgrPaintHost.get())),
      sfxHost_       (std::make_unique<Pom2SfxHost>(controller.get())),
      sfxEditor_     (std::make_unique<sfxbeep::SfxEditor>(sfxHost_.get())),
      hgrSpriteEditor(std::make_unique<hgrsprite::HgrSpriteEditor>(hgrPaintHost.get())),
      ayKeysHost_    (std::make_unique<Pom2AyKeysHost>(controller.get())),
      ayKeysEditor_  (std::make_unique<aykeys::AyKeysEditor>(ayKeysHost_.get())),
      mouseCoordinator_(std::make_unique<pom2::MouseCoordinator>(*controller)),
      networkCoordinator_(std::make_unique<pom2::NetworkCoordinator>()),
      printerCoordinator_(std::make_unique<pom2::PrinterCoordinator>()),
      midiOut_(std::make_unique<pom2::MidiOutputCoordinator>()),
      audioCoordinator_(std::make_unique<pom2::AudioCoordinator>(
          controller->audio(), *controller)),
      devicePanelCoordinator_(std::make_unique<pom2::DevicePanelCoordinator>(
          *controller, *settings)),
      storageCoordinator_(std::make_unique<pom2::StorageCoordinator>()),
      slotCardFactory_(std::make_unique<pom2::SlotCardFactory>()),
      // The rebuild transaction. Every hook is required — the coordinator
      // throws rather than let a half-wired teardown run — and the ORDER is
      // its contract, not this list's: stop host network workers (lock
      // released), then under the lock gate AI requests, drop the
      // non-owning views, and clear the bus.
      slotRebuildCoordinator_(std::make_unique<pom2::SlotRebuildCoordinator>(
          pom2::SlotRebuildCoordinator::Hooks{
              // Only reached after a successful flush, which is the point:
              // history that indexes a topology must not outlive it, and
              // session-only provisioning must not be persisted from it.
              [this] {
                  {
                      // Under the lock: an AI request or a host media swap
                      // can clear the same ring from another thread.
                      std::lock_guard<std::mutex> lk(controller->stateMutex());
                      controller->rewind().clear();
                      // A recording of host input cannot follow its cards out.
                      controller->endInputJournalLocked("the machine's cards were changed");
                  }
                  storageCoordinator_->clearAutoProvisioned();
              },
              [this] { aiServer->detach(); },
              // Drive teardown off the registration inventory, never the card
              // aliases: two coexisting Mockingboard variants left the first
              // card's AudioSource registered against freed memory.
              [this] { unregisterAllAudioSources(); },
              [this] {
                  diskPanels.clear();
                  diskPanel = nullptr;
                  // These are read by panels every frame. The FujiNet card
                  // also owns a listening socket and a worker thread that
                  // SlotBus::clear() joins, so the alias has to go before the
                  // clear, not after it.
              },
              [this] { printerCoordinator_->resetFeedCursor(); },
              // Join FujiNet / SSC workers with the machine lock released.
              // `beginLocked` then destroys the cards; their destructors
              // would otherwise join those threads under stateMutex.
              [this] { stopSlotNetworkWorkers(); },
              [this] {
                  display->setChatMauveCard(nullptr);
                  // Same rule for the card picture source (Videoterm, VidHD): the
                  // card is about to be destroyed with the rest of the bus.
                  clearCardVideoSources();
              },
              [this] {
                  aiServer->attach(controller.get(), display.get(),
                                   primaryDiskII(), primaryHdvCard());
              },
          })),
      slotConfigCoordinator_(
          std::make_unique<pom2::SlotConfigurationCoordinator>()),
      slotProvisioningCoordinator_(
          std::make_unique<pom2::SlotProvisioningCoordinator>(
              *slotCardFactory_, *storageCoordinator_)),
      joystick       (std::make_unique<JoystickInput>()),
      sscPortInput   (SuperSerialCard::kDefaultPort),
      aiServer       (std::make_unique<pom2::AiControlServer>()),
      aiPortInput    (pom2::AiControlServer::kDefaultPort),
      charRomLocale  (pom2::CharRomLocale::ProfileDefault),
      activeProfile  (pom2::SystemProfile::AppleIIPlus)
{
    // Memory viewer writes go through Memory::memWrite under stateMutex,
    // so a byte poked from the UI passes through ROM-write protection and
    // any future I/O hooks just like a CPU store would.
    // Bind every panel in the catalog to its flag BEFORE anything reads or
    // writes panel state: the menus, the palette, the settings round-trip and
    // the browser build's chrome-light startup are all derived from those
    // bindings, and an unbound panel is a menu row that toggles nothing.
    // Who the live machine is, for the panels that persist a setting only on
    // the machines that can own it. `activeProfile` is the authority (the
    // profile transaction commits it at step 0); the persisted
    // `system_profile` key is NOT — the restore paths never write it.
    devicePanelCoordinator_->setProfileProvider(
        [this] { return activeProfile; });
    initializeSessionLoader();
    registerPanels();

    // Load any persisted runtime config. Missing/malformed file → use
    // defaults; the fields below honour the saved values when present.
    settings->load();

    // Probe a few common locations so the binary works whether launched
    // from build/ or the repo root. Apple IIe (16 KB ROM at $C000-$FFFF
    // with internal I/O ROM in $C100-$CFFF) takes precedence: if
    // roms/apple2e.rom is present we run as a IIe (128 KB, 80-col, IIe
    // soft switches). Otherwise the legacy II+ path runs as before.
    namespace fs = std::filesystem;
    static const char* iieRomCandidates[]   = { "roms/apple2e.rom",
                                                "../roms/apple2e.rom",
                                                "../../roms/apple2e.rom" };
    // The ][+ fallback probes what the ][+ PROFILE probes — apple2p.rom
    // first, then the generic apple2.rom — through the same three roots. The
    // hand-kept list here knew only the generic name, so a user holding
    // apple2p.rom alone got "NO ROM" on a first run while README promised
    // the fallback; applyProfile (which does use the profile's list) never
    // runs on a first run because the auto-probed profile IS the saved one.
    std::vector<std::string> romCandidates;
    for (const auto& probe :
         pom2::profileConfig(pom2::SystemProfile::AppleIIPlus).romProbeOrder)
        for (const char* root : { "", "../", "../../" })
            romCandidates.push_back(std::string(root) + std::string(probe));
    // Char ROM probing. Prefer the 4 KB IIe Enhanced variant (mousetext
    // + lowercase) when running in IIe mode; fall back to the 2 KB II/II+
    // ROM otherwise. Both formats are normalised to AppleWin-style
    // csbits in `Memory::loadCharRom`, so the renderer is uniform.
    static const char* charRomIIeCandidates[] = { "roms/apple2e_char.rom",
                                                  "../roms/apple2e_char.rom",
                                                  "../../roms/apple2e_char.rom" };
    static const char* charRomCandidates[]   = { "roms/apple2_char.rom",
                                                "../roms/apple2_char.rom",
                                                "../../roms/apple2_char.rom" };

    // findResource resolves each candidate against the CWD, the build/-
    // relative roots (dev), and the executable-relative / FHS roots
    // (portable bundle, AppImage, /usr/bin). See ResourcePaths.h.
    //
    // "Present" means it LOADS, not that a file of that name exists: a
    // 0-byte or half-copied roms/apple2e.rom used to put the machine in //e
    // mode, fail to load, and never reach the valid apple2p.rom beside it —
    // the documented fallback (//e → ][+ → //c PAL) only worked for a file
    // that was absent (bug hunt 2026-11-18 round 2). The check is the real
    // loader's own staging step (open, size, read); the constructor holds no
    // lock and the worker is not started, so the file I/O is free here.
    const auto mainRomLoads = [](const std::string& path) {
        Memory::AppleIIRomImage image;
        std::string error;
        if (Memory::prepareAppleIIRom(path.c_str(), image, error)) return true;
        pom2::log().warn("ROM", "Skipping " + path + ": " + error);
        return false;
    };
    const auto firstLoadable = [&](pom2::SystemProfile p) -> std::string {
        if (p == pom2::SystemProfile::AppleIIePAL)
            return pom2::findFirstResourceThat(
                std::vector<std::string>(std::begin(iieRomCandidates),
                                         std::end(iieRomCandidates)),
                mainRomLoads);
        if (p == pom2::SystemProfile::AppleIIPlus)
            return pom2::findFirstResourceThat(romCandidates, mainRomLoads);
        return pom2::findFirstResourceThat(
            pom2::profileConfig(p).romProbeOrder, mainRomLoads);
    };
    // A desktop package ships no firmware (bundle.manifest) — it is fetched
    // on request; the browser bundle keeps the //c and //e ROMs. With neither
    // a //e nor a ][+ ROM but the //c firmware present, the machine is the
    // //c PAL — the browser demo's — and the saved-profile catch-up below
    // installs it, ROM and all. The order itself lives in
    // pom2::defaultProfileForRoms, shared with "Reload ROM"
    // (MainWindow::reloadMissingFirmware).
    if (forceIIPlus) launchProfile_ = pom2::SystemProfile::AppleIIPlus;
    std::string probedRom;
    const auto probed = pom2::defaultProfileForRoms(
        [&](pom2::SystemProfile p) {
            std::string r = firstLoadable(p);
            if (r.empty()) return false;
            probedRom = std::move(r);
            return true;
        },
        !forceIIPlus);
    const bool iiePresent    = probed == pom2::SystemProfile::AppleIIePAL;
    const bool iiPlusPresent = probed == pom2::SystemProfile::AppleIIPlus;
    const bool iicOnly       = probed == pom2::SystemProfile::AppleIIcPAL;
    if (iiePresent || iiPlusPresent) romPath = probedRom;
    charRomPath.clear();
    // Restore user-selected character ROM locale (toolbar dropdown).
    // ProfileDefault keeps the legacy auto-probe; anything else maps
    // to a specific file in roms/. The override is applied here BEFORE
    // the probe so the very first frame already shows the chosen font
    // — otherwise applyProfile() catches up a few hundred ms later
    // and the user briefly sees the wrong glyphs.
    charRomLocale = pom2::charRomLocaleFromKey(
        settings->getString("char_rom_locale", "default"));
    if (charRomLocale != pom2::CharRomLocale::ProfileDefault) {
        // resolveCharRomPath probes roms/X, ../roms/X, ../../roms/X —
        // same prefix sweep as the legacy IIe probe, so the override
        // works whether POM2 is launched from the repo root or from
        // build/.
        const std::string overridePath =
            pom2::resolveCharRomPath(charRomLocale);
        if (!overridePath.empty()) {
            charRomPath = overridePath;
        } else {
            // File missing — fall through to the legacy probe so we
            // don't end up with a blank screen, and reset the saved
            // locale so the dropdown reflects what actually loaded.
            charRomLocale = pom2::CharRomLocale::ProfileDefault;
        }
    }
    if (charRomPath.empty() && (iiePresent || iicOnly)) {
        for (const char* p : charRomIIeCandidates) {
            std::string r = pom2::findResource(p);
            if (!r.empty()) { charRomPath = r; break; }
        }
    }
    if (charRomPath.empty()) {
        for (const char* p : charRomCandidates) {
            std::string r = pom2::findResource(p);
            if (!r.empty()) { charRomPath = r; break; }
        }
    }

    // Constructor: the CPU worker is not running yet (controller->start()
    // comes later), so the raw accessor is correct here — there is no
    // second thread to be raced by. Everything past start() uses
    // lockState().
    if (iiePresent) {
        controller->memory().setIIEMode(true);
        const int banks = settings->getInt("ramworks_banks", 1);
        controller->memory().setRamWorksBanks(
            static_cast<uint32_t>(banks > 0 ? banks : 1));
        display->setAuxMemory(controller->memory().auxData());
    }

    if (iicOnly) {
        // Loaded by applyProfile(iic-pal) below, with the //c bank layout.
        romStatus  = "//c firmware only";
        romLoaded_ = false;
    } else if (controller->memory().loadAppleIIRom(romPath.c_str())) {
        romStatus = std::string(iiePresent ? "IIe (128K): " : "loaded: ") + romPath;
        romLoaded_ = true;
    } else {
        romStatus = std::string("No system ROM loaded: ") + romPath;
        romLoaded_ = false;
        // First-launch newcomer with no firmware: greet them with the
        // Welcome panel (folders + expected filenames + Reload button)
        // instead of leaving them staring at a bare "NO ROM" screen.
        show(pom2::PanelId::Welcome) = true;
    }
    controller->memory().loadCharRom(charRomPath.c_str(),
                                     pom2::charRomBank(charRomLocale));

    // Load the MAME floppy sound samples (head step, motor spin, insert
    // click) for both 5.25" and 3.5" form factors. Each FloppySoundDevice
    // instance stores a single sample bank; we have two — one per form
    // factor — wired to DiskIICard / Sony35Drive / SmartPortCard. Probe
    // paths mirror the ROM probe order; the first directory containing
    // either set wins, the other set degrades to silent if absent.
    static const char* floppySampleDirs[] = {
        "roms/floppy_samples",
        "../roms/floppy_samples",
        "../../roms/floppy_samples",
    };
    for (const char* d : floppySampleDirs) {
        const std::string dir = pom2::findResource(d);
        if (dir.empty() || !fs::is_directory(pom2::fsPath(dir))) continue;
        const bool ok525 = controller->floppySound525().loadSamples(
            dir, FloppySoundDevice::FormFactor::FF525);
        const bool ok35  = controller->floppySound35().loadSamples(
            dir, FloppySoundDevice::FormFactor::FF35);
        if (ok525 || ok35) break;
    }
    // A door and a head stop for the 5.25" drive, when the user fetched them
    // (tools/install_drive_extras.py). Local only — see loadExtras.
    for (const char* d : { "roms/floppy_extras", "../roms/floppy_extras",
                           "../../roms/floppy_extras" }) {
        const std::string dir = pom2::findResource(d);
        if (dir.empty() || !fs::is_directory(pom2::fsPath(dir))) continue;
        if (controller->floppySound525().loadExtras(dir) > 0) break;
    }
    // The recorded ImageWriter II bank (Scott Lawrence, CC BY 4.0 — see
    // roms/printer_samples/README.txt). Shipped, unlike the Virtual ][ set
    // below; without it the printer is the synthesiser it always was.
    for (const char* d : { "roms/printer_samples", "../roms/printer_samples",
                           "../../roms/printer_samples" }) {
        const std::string dir = pom2::findResource(d);
        if (dir.empty() || !fs::is_directory(pom2::fsPath(dir))) continue;
        if (printerSound->loadRecordedBank(dir)) break;
    }
    // Virtual ][ Disk II / printer / power-switch recordings. Commercial,
    // local only (gitignored, denied from packages). Missing directory
    // leaves the MAME bank as the only one the mixer can select.
    const auto virtualIIDirs = pom2::virtualIISoundDirectories(
        settings->getString("mechanical_sound_path", ""));
    for (const auto& d : virtualIIDirs) {
        if (d.empty()) continue;
        const std::string dir = pom2::findResource(d);
        if (dir.empty() || !fs::is_directory(pom2::fsPath(dir))) continue;
        const bool drives = controller->floppySound525().loadVirtualII(dir);
        (void)controller->floppySound35().loadVirtualII(dir);
        for (const auto& file : pom2::virtualIISoundFiles(pom2::kVirtualIIPrinterSound)) {
            const auto path = pom2::utf8(pom2::fsPath(dir) / pom2::fsPath(file));
            if (fs::is_regular_file(pom2::fsPath(path)) && printerSound->loadSample(path)) break;
        }
        if (drives) break;
    }
    // One call for the whole host-side audio block — levels, mutes, pans,
    // master, downmix — mirroring `audioCoordinator_->persist()` on the way
    // out (MainWindow_Session.cpp). It used to be hand-rolled here in two
    // separate blocks plus a third inside the printer setup, and the copies
    // had already drifted: `printer_sound_pan` and the cassette mute were
    // written on exit and never read back. One function, one keyspace.
    audioCoordinator_->restore(*settings,
                               controller->speaker(),
                               controller->cassette(),
                               controller->floppySound525(),
                               controller->floppySound35(),
                               *printerSound);

    // Plug all expansion cards in their user-configured slots. The
    // mapping is read from `slot_1_card`..`slot_7_card` settings; absent
    // keys fall back to the legacy defaults (DiskII=6, HDV=5, SSC=2,
    // Clock=4, ChatMauve=7) so first-run users see no regression.
    // The lock is free here (the worker starts later in this ctor), but
    // plugSlotsFromSettings takes the handle rather than the mutex on
    // purpose — its other two callers are already holding it.
    {
        auto st = controller->lockState();
        plugSlotsFromSettings(st);
    }
    // Any FujiNet card it plugged has its transport still closed — opening
    // one is a blocking syscall and must not happen under the lock above.
    (void)startDeferredFujiNetLinks();
    startDeferredSscListeners();

    // ── Restore display + UI prefs from previous session ─────────────
    {
        // Default when the key is absent (fresh install) is the
        // OpenEmulator GPU composite: it is POM2's best-looking colour
        // pipeline and the one the CRT Settings panel is built around. It
        // degrades safely — with no GL shader available `NtscPostProcessor`
        // falls back to the NTSC LUT, so this can't leave a user with a
        // black screen.
        const std::string mode =
            settings->getString("hi_res_mode", "ColorCompositeOE");
        if      (mode == "ColorNTSC")       display->setHiResMode(Apple2Display::HiResMode::ColorNTSC);
        else if (mode == "ColorCompMedium") display->setHiResMode(Apple2Display::HiResMode::ColorCompMedium);
        else if (mode == "ColorComp4Bit")   display->setHiResMode(Apple2Display::HiResMode::ColorComp4Bit);
        else if (mode == "ChatMauveRGB")    display->setHiResMode(Apple2Display::HiResMode::ChatMauveRGB);
        else if (mode == "ColorCompositeOE") display->setHiResMode(Apple2Display::HiResMode::ColorCompositeOE);
        else if (mode == "ColorCompositeOECpu") display->setHiResMode(Apple2Display::HiResMode::ColorCompositeOECpu);
        else if (mode == "MonoWhite")       display->setHiResMode(Apple2Display::HiResMode::MonoWhite);
        else if (mode == "MonoGreen")       display->setHiResMode(Apple2Display::HiResMode::MonoGreen);
        else if (mode == "MonoAmber")       display->setHiResMode(Apple2Display::HiResMode::MonoAmber);
        else if (mode == "ColorAppleWin")   display->setHiResMode(Apple2Display::HiResMode::ColorAppleWin);
        // AppleWin NTSC: only the TV (line-blur) sub-mode is exposed now
        // (Monitor / Idealized were dropped) — force it regardless of any
        // legacy applewin_submode value left in the settings file.
        display->setAppleWinSubMode(Apple2Display::AppleWinSubMode::Tv);

        // Seed the toolbar's colour-side memory from what was just restored,
        // so the first mono → colour round-trip returns to the mode the user
        // is actually looking at rather than to this member's ColorNTSC
        // initialiser. Mattered the moment the default stopped being
        // ColorNTSC.
        {
            const auto m = display->getHiResMode();
            if (m == Apple2Display::HiResMode::MonoWhite ||
                m == Apple2Display::HiResMode::MonoGreen ||
                m == Apple2Display::HiResMode::MonoAmber)
                lastMonoHiResMode_ = m;
            else
                lastColorHiResMode_ = m;
        }

        // Panel visibility: one loop over the registry (MainWindow_Panels.cpp)
        // instead of the 32 hand-written lines that used to live here — and
        // the 32 that mirrored them in the save path, which is where they
        // drifted: seven panels the palette could open had no key at all, so
        // the user opened them and they were gone next launch.
        loadPanelVisibility();
        // Floppy Emu: restore the emulation mode + SD-card root (its NVRAM).
        {
            pom2::FloppyEmuMode fm;
            if (pom2::FloppyEmuDevice::modeFromKey(
                    settings->getString("floppyemu_mode", "smartporthd"), fm))
                floppyEmu->setMode(fm);
            std::string sd = settings->getString("floppyemu_sd_root", "");
            if (sd.empty()) {
                // The Floppy Emu owns a DEDICATED 'floppyemu/' folder — its
                // virtual SD card, kept separate from the Disk Library's
                // disks_5.4/ ・ disks_3.5/ ・ hdv/. Probe the usual cwd anchors and,
                // if none exists, create it so there's always a clear place
                // to drop images.
                namespace fs = std::filesystem;
                std::error_code ec;
                for (const char* c : { "floppyemu", "../floppyemu",
                                       "../../floppyemu" }) {
                    if (fs::is_directory(pom2::fsPath(c), ec)) { sd = c; break; }
                }
                if (sd.empty()) {
#ifdef __EMSCRIPTEN__
                    fs::create_directories("floppyemu", ec);
                    sd = "floppyemu";
#else
                    // Never the working directory: that is $HOME from a
                    // Linux menu, and Contents/Resources inside a macOS .app
                    // (GLFW chdirs there), where a new folder breaks the
                    // bundle's signature. The per-user data dir, absolute,
                    // so the next launch finds the same card.
                    const fs::path own = pom2::userDataDir() / "floppyemu";
                    fs::create_directories(own, ec);
                    sd = pom2::utf8(own);
#endif
                }
            }
            floppyEmu->setSdRoot(sd);
        }
        {
            hgrpaint::HgrPaintEditor::Session hs;
            hs.mode       = settings->getInt   ("hgr_paint_mode",  0);
            hs.page2      = settings->getBool  ("hgr_paint_page2", false);
            hs.zoomIdx    = settings->getInt   ("hgr_paint_zoom",  2);
            hs.ntscColor  = settings->getBool  ("hgr_paint_ntsc",  true);
            hs.fit        = settings->getBool  ("hgr_paint_fit",   true);
            hs.canvasPipeline = settings->getInt("hgr_paint_pipe", 0);
            hs.browserDir = settings->getString("hgr_paint_dir",   "");
            hs.font       = settings->getString("hgr_paint_font",  "");
            hs.fontDir    = settings->getString("hgr_paint_font_dir", "");
            hs.fontRecent = settings->getString("hgr_paint_font_recent", "");
            hgrPaintEditor->restoreSession(hs);
        }
        restorePageMonitorSettings();
        diskInspector_.setFadeSeconds(settings->getFloat("disk_inspector_fade", pom2::diskview::kDefaultFadeSeconds));
        restoreTextEditorSettings();
        controller->rewind().setEnabled(settings->getBool("rewind_enabled", false));
        // History length, in seconds → frames at THIS profile's refresh rate.
        // The panel writes the key (renderRewindWindow); without this read the
        // ring silently came back at its 30 s default on every launch.
        {
            const int histSec = settings->getInt("rewind_history_seconds", 0);
            if (histSec >= 5 && histSec <= 120) {
                const int hz =
                    pom2VideoTiming(controller->getVideoStandard()).refreshHz;
                controller->rewind().setMaxFrames(
                    static_cast<size_t>(histSec) * static_cast<size_t>(hz));
            }
        }
        {
            // The whole Joystick panel binding, not just the square gate:
            // the pad the user chose, the deadzone they dialled and the two
            // invert flags all used to reset to defaults on every launch.
            auto& jb = joystick->binding();
            jb.keyboard = settings->getBool("joystick_keyboard", false);
            const int secondHost = settings->getInt("joystick_second_host", -1);
            jb.secondHost = JoystickInput::validSecondHost(secondHost) ? secondHost : -1;
            for (int i = 0; i < 2; ++i) {
                const int source = settings->getInt("joystick_second_source_" + std::to_string(i), jb.secondSource[i]);
                if (JoystickInput::validSource(source)) jb.secondSource[i] = source;
            }
            jb.squareGate = settings->getBool("joystick_square_gate", jb.squareGate);
            jb.deadzone   = std::clamp(
                settings->getFloat("joystick_deadzone", jb.deadzone), 0.0f, 0.9f);
            jb.invert[0]  = settings->getBool("joystick_invert_x", jb.invert[0]);
            jb.invert[1]  = settings->getBool("joystick_invert_y", jb.invert[1]);
            jb.invert[2]  = settings->getBool("joystick_invert_right_x", jb.invert[2]);
            jb.invert[3]  = settings->getBool("joystick_invert_right_y", jb.invert[3]);
            for (int i = 0; i < 4; ++i) {
                const int src = settings->getInt(
                    "joystick_source_pdl" + std::to_string(i), jb.source[i]);
                if (JoystickInput::validSource(src)) jb.source[i] = src;
                const int paddleMode = settings->getInt("joystick_mode_pdl" + std::to_string(i), JoystickInput::Joystick);
                if (JoystickInput::validMode(paddleMode)) jb.mode[i] = paddleMode;
                jb.velocitySpeed[i] = JoystickInput::validVelocitySpeed(settings->getFloat(
                    "joystick_speed_pdl" + std::to_string(i), 1.0f));
            }
            // -2 is "automatic" (also the absent-key default), and
            // a persisted -1 means the user chose "(none)" and the
            // auto-binder has to keep its hands off (markBindingExplicit).
            const int host = settings->getInt("joystick_host", -2);
            if (host != -2) {
                jb.hostIdx = (host >= 0 && host < JoystickInput::kHostCount)
                                 ? host : -1;
                joystick->markBindingExplicit();
            }
        }
        // Paper + raster density survive a restart; the printed sheets
        // themselves deliberately do not (they are output, like the spool).
        {
            const int paper = settings->getInt("imagewriter_paper", 0);
            if (paper > 0 && paper < static_cast<int>(
                                pom2::ImageWriter::PaperSize::Count))
                imageWriter->setPaperSize(
                    static_cast<pom2::ImageWriter::PaperSize>(paper));
            // Mechanical sound. Its LEVELS come from
            // `audioCoordinator_->restore()` further up (volume, mute and —
            // new — the pan that persist() had always written and nobody
            // read). Only the WIRING is done here; the audio-source
            // REGISTRATION lives at the end of plugSlotsFromSettings()
            // instead, because both slot-rebuild paths (profile switch, Slot
            // Config "Apply") call unregisterAllAudioSources() and then only
            // re-register card-owned sources. Registering here meant the
            // printer went permanently silent after the first profile switch
            // — including the one the constructor itself performs when the
            // saved profile differs from the ROM auto-probe.
            imageWriter->setSoundSink(printerSound.get());

            // Durable printouts, alongside the spool and trace files POM2
            // already writes there.
            {
                std::string herr;
                const auto historyDir = pom2::userDataDir() / "printouts" / "history";
                if (!printerHistory->open(pom2::utf8(historyDir), herr))
                    pom2::log().warn("PrinterHistory", herr);
            }

            imageWriter->setModel(static_cast<pom2::IwModel>(
                std::clamp(settings->getInt("imagewriter_model", 0), 0,
                           static_cast<int>(pom2::IwModel::Count) - 1)));
            imageWriter->setDpi(settings->getInt("imagewriter_dpi",
                                                 imageWriter->dpi()));
            // Line-feed-after-CR switch. Old configs stored a bool; the
            // mode (Auto/On/Off) supersedes it and Auto is the default —
            // it settles the question from the stream itself.
            imageWriter->setAutoFeedMode(
                static_cast<pom2::ImageWriter::AutoFeed>(
                    std::clamp(settings->getInt("imagewriter_autolf_mode",
                        static_cast<int>(pom2::ImageWriter::AutoFeed::Auto)),
                        0, static_cast<int>(
                               pom2::ImageWriter::AutoFeed::Count) - 1)));
            // POM2_TRACE_PRINTER=1 (or =<path>) opens the printer trace
            // before anything can print, so a printout that goes wrong
            // during boot is captured too.
            // A path: read from the wide environment (Utf8Path.h).
            if (const std::string t = pom2::envUtf8("POM2_TRACE_PRINTER"); !t.empty()) {
                if (t != "0") {
                    const std::string path =
                        t == "1"
                            ? pom2::utf8(pom2::userDataDir() / "printouts" /
                               "imagewriter_trace.log")
                            : t;
                    std::string err;
                    if (imageWriter->startTrace(path, err))
                        pom2::log().info("ImageWriter", "Tracing to " + path);
                    else
                        pom2::log().warn("ImageWriter", err);
                }
            }
            printerBackPressure =
                settings->getBool("imagewriter_backpressure", false);
            imageWriter->setRibbon(
                static_cast<pom2::ImageWriter::Ribbon>(
                    std::clamp(settings->getInt("imagewriter_ribbon", 0), 0,
                               static_cast<int>(
                                   pom2::ImageWriter::Ribbon::Count) - 1)));
            const int spd = settings->getInt(
                "imagewriter_speed",
                static_cast<int>(pom2::ImageWriter::Speed::Draft));
            if (spd >= 0 && spd < static_cast<int>(
                                pom2::ImageWriter::Speed::Count))
                imageWriter->setSpeed(
                    static_cast<pom2::ImageWriter::Speed>(spd));
            // From here on the CPU thread drives the mechanism, on the
            // machine's time (PrinterMechanism.h): every later touch of the
            // ImageWriter takes the printer's lock.
            printerCoordinator_->attachPrinter(*imageWriter, *controller);
            printerCoordinator_->mechanism()->setSound(printerSound.get());
            printerCoordinator_->mechanism()->setBackPressure(printerBackPressure);
        }
        sscPortInput       = settings->getInt  ("ssc_port",        sscPortInput);
        diskTurboWhileMotor = settings->getBool("disk_turbo",      diskTurboWhileMotor);
        // Dallas DS1216E "No-Slot Clock" — under the motherboard ROM
        // (Monitor on a II+, $C300/$C800 on a //e) AND under the ROM of
        // the card in `nsclock_slot` (default 1, the Grappler+): the
        // ProDOS NSC drivers scan slot ROMs, and on a II+ nothing else.
        // Default ON (battery-backed RTC for all profiles incl. //c,
        // which never had a slot to host a ThunderClock card).
        controller->noSlotClock().setEnabled(
            settings->getBool("nsclock_enable", true));
        controller->noSlotClock().setSlot(
            settings->getInt("nsclock_slot", 1));
        // Zip Chip in the CPU socket (ZipChip.h) — off by default.
        controller->zipChip().setBootFast(settings->getBool("zip_chip_boot_fast", true));
        controller->setZipChipInstalled(settings->getBool("zip_chip", false));
        // FASTChip //e, the other socket part (FastChip.h) — off by default;
        // the Zip Chip wins if a hand-edited file asks for both.
        controller->fastChip().setPowerOnSpeed(
            static_cast<uint8_t>(std::clamp(settings->getInt("fast_chip_speed", pom2::FastChip::kSpeedMax),
                                            0, int(pom2::FastChip::kSpeedMax))));
        if (!controller->zipChipInstalled())
            controller->setFastChipInstalled(settings->getBool("fast_chip", false));
        // The CRT glass settings, per monitor (CrtPresets.h). Builds `ntscFx`
        // with the look of the current display mode; its GL side stays lazy.
        loadCrtSettings();
        crtEffectsEnabled = settings->getBool("crt_effects_enabled",
                                              crtEffectsEnabled);
        monitorArtworkEnabled = settings->getBool("monitor_artwork", monitorArtworkEnabled);
        // Own the renderer up-front (ctor is GL-free; initialize() stays lazy)
        // so the settings panel and persistence can bind to its tunables even
        // before the 3D view is first toggled on.
        if (!voxel3d_) voxel3d_ = std::make_unique<pom2::Voxel3DRenderer>();
        // Same slider-range clamps as the NTSC params above: negative depth
        // extrudes the slab away, fill 0 makes every cube invisible, and
        // ambient >1 flips the diffuse term — all persisted, so a stray
        // Ctrl+click-typed value would survive restarts.
        voxel3d_->voxelDepth  = std::clamp(settings->getFloat("voxel_depth",      voxel3d_->voxelDepth),  0.0f, 12.0f);
        voxel3d_->colorShift  = std::clamp(settings->getFloat("voxel_colorshift", voxel3d_->colorShift),  0.0f, 24.0f);
        voxel3d_->cubeFill    = std::clamp(settings->getFloat("voxel_fill",       voxel3d_->cubeFill),    0.2f, 1.0f);
        voxel3d_->ambient     = std::clamp(settings->getFloat("voxel_ambient",    voxel3d_->ambient),     0.0f, 1.0f);
        voxel3d_->superSample = std::clamp(settings->getInt  ("voxel_supersample", voxel3d_->superSample), 1, 4);
        voxel3d_->mono          = settings->getBool("voxel_mono",          voxel3d_->mono);
        voxel3d_->perColorDepth = settings->getBool("voxel_percolor_depth", voxel3d_->perColorDepth);
        const std::string asp = settings->getString("aspect_mode", "");
        if      (asp == "crt43")    aspectMode = AspectMode::Crt43;
        else if (asp == "integer")  aspectMode = AspectMode::Integer;
        else if (asp == "measured") aspectMode = AspectMode::Measured;
        else if (asp == "square")   aspectMode = AspectMode::Square;

        // Interface appearance. Only stored here — the theme is applied by
        // `setDpiScale()`, which main() calls right after construction with
        // the monitor's content scale (unknown at this point). Clamped so a
        // hand-edited state.cfg can't leave the UI unusably small or huge.
        uiAccent_ = pom2::accentFromKey(
            settings->getString("ui_accent",
                                pom2::accentKey(uiAccent_)).c_str());
        uiScale_  = std::clamp(settings->getFloat("ui_scale", uiScale_),
                               pom2::kUiScaleMin, pom2::kUiScaleMax);
        // Two-finger pinch: the platform's direction (spread = zoom in)
        // unless the user reversed it (View ▸ Interface ▸ Zoom).
        pom2::pinch::router().setInverted(settings->getBool("pinch_zoom_inverted", false));
        // Docking: has a layout already been seeded into imgui.ini? Without
        // this the default layout would be rebuilt on every launch, throwing
        // away whatever the user had docked.
        dockSeeded_ = settings->getBool("ui_dock_seeded", false);
        libraryFavourites_ = pom2::splitSettingList(settings->getString("library_favourites", ""));
        libraryRecents_    = pom2::splitSettingList(settings->getString("library_recents", ""));
        if (libraryRecents_.size() > kMaxLibraryRecents)
            libraryRecents_.resize(kMaxLibraryRecents);
#ifdef __EMSCRIPTEN__
        // Browser startup is intentionally chrome-light: keep only the menu,
        // toolbar, Apple II Screen window, and bottom status bar. Users can
        // still open panels from the menus after boot.
        //
        // FIRST VISIT ONLY, since 2026-09-01. This block used to run on every
        // browser launch, which was harmless while the browser build had no
        // persistence at all and actively wrong once it did: the settings
        // store had just restored the visitor's panels three lines above
        // (loadPanelVisibility), and this closed every one of them again. A
        // returning visitor gets what they left; a new one gets the curated
        // opening. `empty()` is the honest test — no state.cfg in IDBFS, or
        // an IDBFS that could not be read.
        if (settings->empty()) {
            display->setHiResMode(Apple2Display::HiResMode::ColorCompMedium);
            lastColorHiResMode_ = Apple2Display::HiResMode::ColorCompMedium;
            // Was 28 assignments naming 28 panels, which meant every panel
            // added after it was written stayed open on the browser build —
            // the list could only rot in one direction. The registry knows
            // all of them.
            hideAllPanels();
            monitorArtworkEnabled = false;
            // …except the greeting a browser user with no ROM still needs:
            // the constructor opened it above, and chrome-light is about
            // chrome.
            if (!romLoaded_) show(pom2::PanelId::Welcome) = true;
        }
        // Seed the Apple II Screen alone (2026-10-23; it used to open beside
        // Drives, `wasm_screen_drives_layout`). Once per visitor, returning
        // ones included, so a layout from that time gets it once too; later
        // visits keep their panels and docking through state.cfg and
        // imgui.ini. The Emulation preset still assigns the storage panels
        // to a right column, so one opened from the menus docks there
        // instead of floating over the screen.
        if (!settings->getBool("wasm_screen_only_layout", false)) {
            hideAllPanels();
            if (!romLoaded_) show(pom2::PanelId::Welcome) = true;
            dockSeeded_ = true;
            pendingDockLayout_ = DockLayout::Emulation;
            dockLayoutRequested_ = true;
            settings->setBool("wasm_screen_only_layout", true);
        }
#endif
    }

    // Disk II / HDV / CFFA / SmartPort media are restored by
    // StorageCoordinator::restoreMediaFromSettings(), at the end of
    // plugSlotsFromSettings() above — one pass against the finished topology
    // rather than a second one here.
    //
    // This block used to do it, and it ran AFTER the plug pass, so every image
    // was opened twice at startup. It also called insertDisk() with the
    // default argument, so drive 2 was never restored at all: its path was
    // persisted on exit and silently ignored on the next launch.

    // ── Restore previously-mounted 3.5" disks ─────────────────────────
    // Same pattern as the 5.25" / HDV restore above. Only honour the
    // paths when the file still exists; silently skip otherwise so a
    // moved / deleted image doesn't block startup.
    {
        std::error_code ec;
        // Write-back BEFORE the mount: `mount35` reads the flag off the image
        // to decide what the staged copy inherits, and the drive presents a
        // medium with write-back off as write-protected. Persisting only the
        // paths meant a user who had opted in got the disk back read-only on
        // every launch — and lost the session's writes at the next eject.
        for (int drive = 1; drive < EmulationController::kSony35Drives; ++drive)
            controller->connectExternalSony35(drive, settings->getBool(
                "disk35_connected_" + std::to_string(drive + 1), false));
        for (int drive = 0; drive < EmulationController::kSony35Drives; ++drive) {
            const auto suffix = std::to_string(drive + 1);
            const bool wb = settings->getBool("disk35_writeback_" + suffix,
                                               pom2::mediaWritableByDefault());
            auto& image = controller->disk35(drive);
            image.setWriteBackEnabled(wb);
            const auto path = settings->getString("disk35_path_" + suffix, "");
            const bool present = !path.empty() && fs::is_regular_file(pom2::fsPath(path), ec);
            // Not found (a drive not plugged in yet): keep the key, or the
            // quit-time writer records the empty drive as "" for good.
            if (!path.empty() && !present)
                settings->holdUnresolvedPath("disk35_path_" + suffix);
            const bool mounted = present &&
                                 controller->mount35(drive, path, /*click=*/false);
            // Migrate on EVERY path, the empty / missing / failed ones too:
            // skipping it left a legacy `false` on the drive for good, and
            // every disk mounted there later came up write-protected with no
            // UI to undo it (bug hunt 2026-09-29). With nothing mounted there
            // is nothing to notch, and the flag simply reverts.
            std::vector<std::string> warnings;
            image.setWriteBackEnabled(pom2::StorageCoordinator::migrateLegacyWriteBack(
                wb, mounted ? std::vector<std::string>{ path }
                            : std::vector<std::string>{}, warnings));
            for (const auto& w : warnings) pom2::log().warn("Sony35", w);
        }
    }

    // Cold-start the selected ROM with restored media already mounted.
    // The firmware controls automatic boot: IIe scans slots 7 down to 1,
    // and Enhanced IIe accepts HDV as well as Disk II. The monitor also
    // clears the freshly-zeroed text page and prints the machine banner.
    //
    // The machine is NOT set running here. It used to be, and the saved
    // profile restored a few lines below (a fresh install's default is the
    // PAL //e, the auto-probe an NTSC one) then cold-booted it a SECOND time
    // a few milliseconds later: the first boot had already begun its beep
    // at the NTSC clock, the second cut it and started it again at the PAL
    // one — "the sound skips at start-up, sometimes", sometimes being how
    // far the worker got before the switch (2026-11-25). The worker is
    // started once, at the end of this constructor, on the settled machine.
    controller->coldBoot();

    // ── AI control server (loopback HTTP) ────────────────────────────────
    // Wire the bridge once the emulator core is alive so the server's
    // first request hits a fully-formed emulator. Auto-start only if
    // the last session left it on — fresh users opt in via the panel.
    aiPortInput   = settings->getInt   ("ai_control_port",   aiPortInput);
    aiTokenInput  = settings->getString("ai_control_token",  "");
    aiEnvToken_   = pom2::AiControlServer::environmentToken();   // beats it, every start
    aiServer->attach(controller.get(), display.get(), primaryDiskII(), primaryHdvCard());
    aiServer->setAuthToken(aiEnvToken_.empty() ? aiTokenInput : aiEnvToken_);
    aiServer->setProfileLabel(std::string(pom2::profileConfig(activeProfile).displayName));
    if (settings->getBool("ai_control_enable", false)) {
        aiServer->start(static_cast<uint16_t>(aiPortInput));
    }

    // Determine the active profile from what the legacy boot path
    // resolved. If a `system_profile` setting was persisted from a
    // previous launch AND it disagrees with the auto-detected one, the
    // user explicitly picked that profile last time — honour it via a
    // full cold reset via applyProfile() (which the menu also calls).
    activeProfile = iiePresent ? pom2::SystemProfile::AppleIIe
                               : pom2::SystemProfile::AppleIIPlus;
    // `--ii-plus` (forceIIPlus) must win over any persisted profile: it was
    // requested precisely to avoid the IIe path. Without this guard the
    // saved-profile catch-up below would re-apply a saved iie/iic/iic+ and
    // silently defeat the flag. (forceIIPlus already suppressed the IIe ROM
    // probe above, so activeProfile is AppleIIPlus here.)
    //
    // A fresh install (no `system_profile` key) defaults to **//e Enhanced
    // PAL**: 50 Hz European timing is what the French Touch / DIX demo corpus
    // POM2 benchmarks against is written for, and it is a superset machine —
    // 128 K, 65C02, 80 columns, all seven slots free. It is expressed as a
    // default for `getString` rather than as a new `activeProfile` initialiser
    // so the catch-up below runs `applyProfile` for it, which is what actually
    // installs the PAL video standard, the 20280-cycle frame budget and the
    // per-card clock updates. Falls back to the auto-probed profile when no
    // //e ROM was found (a PAL //e with no //e ROM would just fail to boot).
    const std::string defaultProfile =
        iiePresent ? std::string("iie-pal")
                   : iicOnly ? std::string("iic-pal") : std::string();
    const std::string savedProfile =
        forceIIPlus ? std::string()
                    : settings->getString("system_profile", defaultProfile);
    if (!savedProfile.empty()) {
        const pom2::SystemProfile saved = pom2::profileFromKey(savedProfile);
        if (saved != activeProfile) {
            // Saved choice differs from auto-probe — re-run the full
            // profile machinery (slots will replug, ROMs reload, etc.).
            // A RESTORE, not a choice: nothing to persist. It also runs
            // before main() can call setKioskMode, so `!settingsReadOnly()`
            // was still true and a `--kiosk` launch wrote state.cfg (bug
            // hunt 2026-10-16). The normal exit persists the profile anyway.
            restoringSavedProfile_ = true;
            applyProfile(saved);
            restoringSavedProfile_ = false;
        } else {
            // Same profile but the user might have selected a non-default
            // CPU mode override. Apply it.
            const auto& cfg = pom2::profileConfig(activeProfile);
            const M6502::CpuMode resolved = resolveCpuMode(cfg.defaultCpu);
            auto st = controller->lockState();
            if (resolved != st.cpu().getCpuMode())
                st.cpu().setCpuMode(resolved);
        }
    }
    // The saved profile may want firmware this tree does not have (a //e
    // chosen before the ROMs went away): its switch is refused and nothing
    // is loaded. Land on the //c firmware this tree does carry, as a restore.
    if (iicOnly && !romLoaded_ && activeProfile != pom2::SystemProfile::AppleIIcPAL) {
        restoringSavedProfile_ = true;
        applyProfile(pom2::SystemProfile::AppleIIcPAL);
        restoringSavedProfile_ = false;
    }
    if (iicOnly && !romLoaded_) show(pom2::PanelId::Welcome) = true;
    // The //c 40/80 key (Machine menu): a physical setting, applied once.
    controller->lockState().memory().setIic40ColumnSwitch(
        settings->getBool("iic_40col_switch", false));
    // The //e Shift-key mod (Machine menu), a wire someone soldered in.
    controller->lockState().memory().setShiftKeyMod(
        settings->getBool("keyboard_shift_key_mod", false));
    // …and the ][ / ][+ ones (0 none, 1 SW2, 2 PADDL2/3, 3 SW0/1).
    controller->lockState().memory().setIiShiftWiring(pom2::PaddleInputs::IiShiftWiring(
        std::clamp(settings->getInt("keyboard_shift_key_mod_ii", 0), 0, 3)));
    // Is anything plugged into the game port (Machine menu)? Default yes.
    controller->lockState().memory().setGamePortConnected(
        settings->getBool("game_port_connected", true));
    controller->lockState().memory().setJoyportMode(settings->getInt("joystick_joyport", 0));
    // The card monitor switch (Display ▸ Card Monitor).
    { auto st = controller->lockState(); applyCardMonitorSetting(); }
    // Profile-specific floppy motor pitch — applies only to the 5.25"
    // bank. The 3.5" instance keeps motorPitch=1.0 because the 35_*.wav
    // samples are already recorded at the Sony 800K cadence, so a pitch
    // bump would over-shift them. applyProfile() already calls
    // setMotorPitch internally; do it here for the paths that don't go
    // through applyProfile (auto-probe matching the saved profile, or
    // no saved profile at all).
    controller->floppySound525().setMotorPitch(floppyMotorPitchForProfile(activeProfile));
    updateDriveSoundBank();

    // The machine's snapshot identity, unconditionally — `applyProfile` step
    // 10 sets it, and the two branches above that SKIP applyProfile (the
    // saved profile already matches the auto-probe, or `--ii-plus`) left it at
    // 0. A zero id makes the guard dead both ways: every snapshot taken this
    // session is stamped "unknown", and a snapshot from a real profile loads
    // onto this machine unchallenged. Cheap and idempotent when applyProfile
    // did run.
    controller->setMachineId(pom2::snapshotMachineId(activeProfile));

    // activeProfile is now fully resolved (auto-probe + saved-profile
    // catch-up). Refresh the AI server's cached label: the wiring above set it
    // from the still-default activeProfile (AppleIIPlus) BEFORE resolution, and
    // when the saved profile matches the auto-probe the applyProfile() path
    // (which also refreshes the label) is skipped — so /status would otherwise
    // report the wrong machine (e.g. "Apple ][+" while running a //e).
    aiServer->setProfileLabel(std::string(pom2::profileConfig(activeProfile).displayName));

    // Power on once, with the profile, its clock and its cards settled (see
    // the cold boot above) — and NOT YET: render() does it after the window's
    // first frames (powerOnWhenReady).
    powerOnPending_ = true;
#ifdef __EMSCRIPTEN__
    // The browser starts at once: its first main-loop turn restores the
    // saved session and that session's run mode (main.cpp,
    // restoreBrowserSession). A power-on a few frames later called start()
    // over it and set a session saved PAUSED running again — the browser
    // smoke test's "//c paused session restore".
    powerOnNow();
#endif
}

// The machine starts once the window can keep up with it.
//
// The speaker (and every cycle-stamped audio source) plays the guest's
// toggles a lead behind the audio clock (SpeakerDevice::playbackLeadSeconds). The
// window's first frames compile shaders and upload the screen, keyboard and
// drive textures, some of it under the state lock: the CPU worker stalled
// for longer than that lead, the audio cursor overtook the toggles, and the
// start-up beep was purged or re-anchored in the middle — "the sound is
// wrong at the very beginning". So power-on waits for two frames in a row
// that took under 50 ms (the one-time work is done), or thirty frames at
// most. A command-line action that drives the machine starts it at once
// (powerOnNow, called by main.cpp before its deferred actions).
void MainWindow::powerOnWhenReady()
{
    if (!powerOnPending_) return;
    ++powerOnFrames_;
    powerOnQuietFrames_ = ImGui::GetIO().DeltaTime < 0.05f ? powerOnQuietFrames_ + 1 : 0;
    if ((powerOnFrames_ >= 3 && powerOnQuietFrames_ >= 2) || powerOnFrames_ >= 30) powerOnNow();
}

void MainWindow::powerOnNow()
{
    if (!powerOnPending_) return;
    powerOnPending_ = false;
    // Wide audio for the first seconds of the machine (AudioWarmup.h): its
    // clock starts now, not when the settings were restored.
    if (audioCoordinator_) audioCoordinator_->beginWarmup();
    controller->start();      // sets the mode to Running and spawns the worker
}

// Out-of-line accessor bodies — these need EmulationController and
// Apple2Display to be complete types, which is true here but not in
// MainWindow.h (where both are forward-declared so consumers don't drag
// in the whole subsystem cone). Public API behaviour unchanged.
EmulationController& MainWindow::emul()       { return *controller; }
Apple2Display&       MainWindow::displayRef() { return *display; }

bool MainWindow::startAiControlFromCli(unsigned short port, std::string& errOut)
{
    // `setAuthToken("")` used to run UNCONDITIONALLY here, so `--ai-control`
    // threw away whatever `ai_control_token` the user had configured in the
    // panel and opened the control plane — /mem, /disk, /snapshot/load —
    // to every local process, silently, on a flag that reads like "turn the
    // feature on". The CLI now honours the configured secret. With none set it
    // starts the way the panel does — token-less, loopback-only, behind the
    // Origin/Host rebinding fence in checkAuth — and says so in the log.
    //
    // Precedence: POM2_AI_CONTROL_TOKEN (a CI step that must not write the
    // settings file) beats `ai_control_token` from state.cfg — here as at
    // every start (AiControlServer::environmentToken, read by the ctor).
    // A variable that is only whitespace counts as unset.
    if (aiEnvToken_.empty()) aiEnvToken_ = pom2::AiControlServer::environmentToken();
    const std::string token = aiEnvToken_.empty() ? aiTokenInput : aiEnvToken_;
    const std::string enforced = pom2::AiControlServer::normalizeToken(token);
    if (!enforced.empty() && enforced.size() < pom2::AiControlServer::kMinTokenLength) {
        pom2::log().warn("CLI",
            "ai_control_token is shorter than " +
            std::to_string(pom2::AiControlServer::kMinTokenLength) +
            " characters — the server's backoff slows a guess, it does not "
            "stop one");
    }
    aiServer->attach(controller.get(), display.get(), primaryDiskII(), primaryHdvCard());
    aiServer->setAuthToken(token);
    if (enforced.empty()) {
        pom2::log().warn("CLI",
            "AI control starting token-less: loopback only, native clients "
            "only (browser pages are fenced by Origin/Host). Set "
            "ai_control_token or $POM2_AI_CONTROL_TOKEN to require a secret.");
    }
    if (!aiServer->start(port)) {
        errOut = "cannot listen on 127.0.0.1:" + std::to_string(port);
        return false;
    }
    pom2::log().info("CLI", "AI control listening on 127.0.0.1:" +
                              std::to_string(port));
    aiControlFromCliOnly_ = true;
    return true;
}

MainWindow::~MainWindow()
{
    if (auto queue = controller->sessionLoadQueue()) queue->close();
    // Stop the AI control server BEFORE the CPU worker — pending requests
    // hold `controller->stateMutex()` and call into `controller->memory()` /
    // `controller->cpu()`; we want them quiesced before we tear anything
    // else down. The server's destructor would do the same on member
    // destruction order, but doing it here keeps the dependency obvious.
    aiServer->stop();
    if (diskSwapHold_) diskSwapHold_->settle(false);
    diskSwapHold_.reset();
    controller->stop();
    memHeatmap_->detach(*controller);   // Memory and the debugger point into it
    debuggerPanel->detachTrace(*controller);   // so does the debugger's trace
    // A WAV take in progress: the audio thread must stop pushing into the
    // ring before the ring dies. The take itself is dropped (no name chosen).
    if (wavRing_) controller->audio().setCaptureRing(nullptr);
    saveMidiTakeAtQuit();   // a .mid take nobody stopped, rather than dropped

    // Flush every mounted medium while all cards are still alive.  The old
    // teardown only covered Disk II and 3.5-inch drives, so dirty HDV/CFFA
    // blocks vanished on quit without even attempting a host write.
    std::string shutdownFlushError;
    if (!flushSlotMedia(shutdownFlushError)) {
        pom2::log().error("Disk", "save-on-shutdown failed: " + shutdownFlushError);
    }

    // What the printer still holds goes to the history before it dies with
    // the window: at Draft speed the guest is done minutes before the head
    // is, and a LIST with no form feed leaves its sheet on the platen —
    // neither reached printouts/history on quit (bug hunt 2026-11-18). The
    // LaserWriter's jobs are not waited for: that is an external interpreter.
    if (imageWriter && printerHistory && printerHistory->isOpen()) {
        pumpImageWriter();
        if (auto* mech = printerCoordinator_->mechanism()) {
            {
                auto st = controller->lockState();
                mech->advanceTo(st.memory(), true);   // the cards' last bytes
            }
            auto lk = mech->lock();
            if (imageWriter->modelProfile().lineage != pom2::IwLineage::PostScript) {
                imageWriter->flushPending();
                if (!imageWriter->currentPageBlank()) imageWriter->formFeed();
            }
            archiveNewPrinterPages();
        }
    }
    // The controller outlives this window's members; it must not drive a
    // printer that is about to go (PrinterCoordinator's destructor would too).
    printerCoordinator_->detachPrinter();

    // Detach every audio source BEFORE any member is destroyed.
    //
    // AudioDevice keeps raw pointers and dereferences them from the miniaudio
    // callback thread every ~5 ms, and `controller->stop()` only parks the CPU
    // worker — it never touches audio. Member destruction then runs in reverse
    // declaration order, and `controller` (which owns the AudioDevice that
    // finally drains the callback) is the FIRST member, hence the last to go:
    // everything else, `printerSound` included, dies while the callback is
    // still live. Card-owned sources were safe by accident, because
    // ~EmulationController tears down Memory (and the SlotBus) after
    // audioDev.reset(); the first MainWindow-owned source inverted that.
    unregisterAllAudioSources();

    // Free the paint/sprite editors' GPU textures while the GL context is
    // still current (same window teardown order as the About-photo texture).
    // "Still current" is a guarantee main() makes, not a property of being a
    // destructor: MainWindow is owned by a unique_ptr there and reset()
    // BEFORE ImGui_ImplOpenGL3_Shutdown / glfwDestroyWindow / glfwTerminate.
    // It used to be a plain local, so every glDelete* below (and
    // ~Voxel3DRenderer's) ran after glfwTerminate() had already torn the
    // context down — a driver-dependent crash on the way out.
    if (hgrPaintEditor)  hgrPaintEditor->releaseGL();
    if (pageMonitor_)    pageMonitor_->releaseGL();
    if (textEditor_)     textEditor_->releaseGL();
    if (hgrSpriteEditor) hgrSpriteEditor->releaseGL();
    if (imageWriterPanel) imageWriterPanel->shutdown();

    // Deferred 3.5" write-backs (a firmware eject hands its payload to the
    // controller's queue thread) must be on disk BEFORE the settings that
    // describe the media are written, and while the log is still being
    // written where the user can read it. Without this the only drain was
    // ~EmulationController's, long after both. Takes no lock, and must not:
    // the queue takes `stateMutex` itself to report each commit.
    controller->drainDeferredWriteBacks();

    // Everything the next launch needs to look like this one. Extracted to
    // MainWindow_Session.cpp so the browser build — whose MainWindow is never
    // destroyed, see that file — can call it on a heartbeat. `false`: the
    // flush above already ran, under the lock.
    persistSession(false);

    diskInspector_.releaseTextures();
    if (aboutImageTex_) {
        GLuint t = aboutImageTex_;
        glDeleteTextures(1, &t);
        aboutImageTex_ = 0;
    }
    if (ftLogoTex_) {
        GLuint t = ftLogoTex_;
        glDeleteTextures(1, &t);
        ftLogoTex_ = 0;
    }
    if (appleLogoTex_) {
        GLuint t = appleLogoTex_;
        glDeleteTextures(1, &t);
        appleLogoTex_ = 0;
    }
    if (kbImageTex_) {
        GLuint t = kbImageTex_;
        glDeleteTextures(1, &t);
        kbImageTex_ = 0;
    }
    if (cardMonitorTex_) {
        GLuint t = cardMonitorTex_;
        glDeleteTextures(1, &t);
        cardMonitorTex_ = 0;
    }
}

// ─── Slot configuration ─────────────────────────────────────────────────
//
// `plugSlotsFromSettings()` is the single source of truth for which card
// is in which slot. It reads `slot_1_card`..`slot_7_card` from the runtime
// settings store, falling back to the historical defaults below when a
// slot key is absent (so first-run users see no regression). Each card is
// constructed with its slot number passed to the constructor — the slot
// is baked into card slot ROMs (PR#n entry points, ProDOS unit numbers,
// etc.) so we can't just plug a "slot-2-style" SSC into slot 5 and expect
// PR#5 to find it.
//
// Validation: each card-type identifier appears in at most one slot. A
// duplicate request logs a warning and skips the second instance. Empty
// slots are simply not plugged.
//
// Identifiers (canonical strings stored in settings):
//   ""           empty slot
//   "diskii"     DiskIICard
//   "hdv"        ProDOSHardDiskCard
//   "ssc"        SuperSerialCard
//   "clock"      ClockCard
//   "chatmauve"  LeChatMauveCard
//   "mouse"      MouseCard (Phase 4 — falls through with a warning until then)
//   "mockingboard"  MockingboardCard (Sweet Microsystems A/C — 6522×2 + AY×2)

// ─── Audio-source inventory ──────────────────────────────────────────────
//
// See MainWindow.h: AudioDevice holds raw pointers that the miniaudio
// callback thread dereferences, so every source registered here must be
// unregistered before the SlotBus destroys the card that owns it. Going
// through this pair (rather than the named `*Card` aliases) is what makes
// that hold for multi-instance configurations — two Mockingboard variants,
// a future second Phasor — without each new card type having to remember
// to add a line to two teardown blocks.

void MainWindow::registerAudioSource(AudioSource* src)
{
    // Idempotent, and it stays idempotent: the printer sound is re-registered
    // from every plugSlotsFromSettings() pass, and a double entry would mix
    // the source twice and then dangle after a single removeSource().
    audioCoordinator_->registerSource(src);
}

void MainWindow::unregisterAllAudioSources()
{
    audioCoordinator_->unregisterAll();
}

// ─── Screenshot ───────────────────────────────────────────────────────────

// ─── Keyboard ─────────────────────────────────────────────────────────────

// ─── Paste ───────────────────────────────────────────────────────────────

// ─── Texture upload ──────────────────────────────────────────────────────

// ─── Disk Library favourites / recents ───────────────────────────────────

// ─── Command palette ─────────────────────────────────────────────────────
//
// One list, one dispatch switch. Adding a command means one line in
// buildCommands() plus one `if` in runCommand() — deliberately not a
// registration mechanism with callbacks, because the whole value of the
// palette is that every command is visible in one place when you read it.

// ─── Docking ─────────────────────────────────────────────────────────────

void MainWindow::renderDockSpace()
{
    // The dockspace covers the viewport WORK area, which the main menu bar,
    // the toolbar and the status bar have each already reserved a slice of
    // (all three are `BeginViewportSideBar` windows). So the chrome is never
    // overlapped and never needs hardcoded offsets.
    //
    // PassthruCentralNode: when nothing is docked in the middle, the central
    // node draws no background. Without it an empty centre is a grey slab
    // covering the whole work area.
    dockspaceId_ = ImGui::DockSpaceOverViewport(
        ImGui::GetID("POM2_DockSpace"), ImGui::GetMainViewport(),
        ImGuiDockNodeFlags_PassthruCentralNode);

    // Seed the default layout the first time POM2 runs with docking (or when
    // the user picks a preset). Gated on a persisted flag rather than on "is
    // the node empty": DockSpaceOverViewport has already created the node by
    // this point, so emptiness can't distinguish "fresh install" from "user
    // undocked everything on purpose".
    if (!dockSeeded_) {
        dockSeeded_          = true;
        dockLayoutRequested_ = true;
        pendingDockLayout_   = DockLayout::Reset;
    }
    selectDebugTabs();
    if (dockLayoutRequested_) {
        dockLayoutRequested_ = false;
        applyDockLayout(pendingDockLayout_);
    }
}

void MainWindow::selectDebugTabs()
{
    if (debugTabsFrames_ <= 0) return;
    --debugTabsFrames_;
    // What ImGui::FocusWindow does for a docked window, without moving the
    // keyboard focus: ask the window's tab bar to show its tab.
    // (Two names in one group: the later one wins — the Apple II Screen over
    // the Beam Inspector.)
    for (const char* name : {"Debugger", "Watch", "Screen Inspector", "Apple II Screen"})
        if (ImGuiWindow* w = ImGui::FindWindowByName(name))
            if (w->DockNode && w->DockNode->TabBar)
                w->DockNode->TabBar->NextSelectedTabId = w->TabId;
    // The inspector shares its group with the Apple II Screen, which takes
    // its tab back unless the inspector also holds the focus. (The keyboard
    // still reaches the Apple II: the inspector does not capture it.)
    if (debugTabsInspector_) ImGui::SetWindowFocus("Screen Inspector");
}

void MainWindow::applyDockLayout(DockLayout preset)
{
    if (dockspaceId_ == 0) return;

    // Mini-Apple II is a composition drawn for ONE window size (the owner's
    // reference capture, 914 x 780 points: the screen in its frame over the
    // keyboard, Drives beside them); every other layout adapts to the window
    // as it is. The window is resized first and the layout built on the NEXT
    // frame: the split sizes are computed from the dock space's size, and
    // built in the same frame they kept the old window's (the side column
    // came out at 58 % instead of 37.5 %).
    if (preset == DockLayout::Reset && dockLayoutByUser_ && window && !kiosk_ && !miniSizeAsked_) {
        const int tw = static_cast<int>(914.0f * uiScale_), th = static_cast<int>(780.0f * uiScale_);
        int w = 0, h = 0;
        glfwGetWindowSize(window, &w, &h);
        if (w != tw || h != th) {
            glfwSetWindowSize(window, tw, th);
            miniSizeAsked_ = true;                 // once: a screen too small may refuse it
            pendingDockLayout_ = preset;
            dockLayoutRequested_ = true;
            return;
        }
    }
    miniSizeAsked_ = false;

    // Rebuild from scratch. RemoveNode undocks everything first, so windows
    // the preset doesn't mention end up floating rather than stuck in a
    // stale node.
    ImGui::DockBuilderRemoveNode(dockspaceId_);
    ImGui::DockBuilderAddNode(dockspaceId_, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspaceId_,
                                  ImGui::GetMainViewport()->WorkSize);

    // `centre` is rebound by each split to the *remaining* opposite side, so
    // successive splits carve off the outside and leave the screen in the
    // middle. SetNodeSize above matters: split ratios are computed against
    // the node's size, and without it the first split's sizes are unreliable.
    ImGuiID centre = dockspaceId_;
    ImGuiID right = 0, rightLower = 0, bottom = 0;

    // A layout is a set of panels as much as a place for them: choosing one
    // shows ITS panels and closes every other, so no stray tab crowds it
    // (a dozen tabs beside the Debugger is not a debug layout). Any panel
    // is one menu click away again. Two are never closed: the card monitor
    // opens itself when a card has a picture, and the welcome page is the
    // first-run guide.
    using P = pom2::PanelId;
    // Slot Configuration is offered by a layout only on a machine that HAS
    // slots: a //c or a //c Plus has ports, and a tab about slots there is a
    // tab about nothing (it stays reachable from the Devices menu).
    //
    // Only for a layout the user CHOSE. The one POM2 applies by itself on a
    // first run places the windows and touches no visibility: a fresh
    // install keeps the catalog's defaults, and the browser's persistence
    // smoke test opens Drives from the Devices menu — with Drives forced
    // open at start-up its click closed the panel (CI, 2026-11-25).
    const bool byUser = dockLayoutByUser_;
    dockLayoutByUser_ = false;
    const bool hasSlots = !pom2::profileConfig(activeProfile).noPhysicalSlots;
    const auto showOnly = [this, hasSlots, byUser](std::initializer_list<P> keep) {
        if (!byUser) return;
        for (const pom2::PanelInfo& info : pom2::kPanelCatalog) {
            if (info.id == P::CardMonitor || info.id == P::Welcome) continue;
            show(info.id) = std::find(keep.begin(), keep.end(), info.id) != keep.end() &&
                            (info.id != P::SlotConfig || hasSlots);
        }
    };

    switch (preset) {
        case DockLayout::Reset:
            focusDefaultDrives_ = true;
            showOnly({P::Drives, P::DiskLibrary, P::SlotConfig, P::Keyboard});
            // Mini-Apple II is the machine on a desk: its monitor has its
            // frame — the ONLY layout that has it (owner, 2026-11-29). Its
            // window size is set above, before the splits are computed.
            if (byUser) monitorArtworkEnabled = true;
            right      = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right,
                                                     0.375f, nullptr, &centre);
            bottom     = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down,
                                                     0.37f, nullptr, &centre);
            rightLower = right;
            break;
        case DockLayout::Emulation:
            // No inspectors: one right column, all storage. No monitor
            // frame: the picture takes the room.
            if (byUser) monitorArtworkEnabled = false;
            right = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right,
                                                0.32f, nullptr, &centre);
            rightLower = right;
            showOnly({P::Drives, P::DiskLibrary, P::SlotConfig});
            break;
        case DockLayout::Debug:
            // Two halves: the picture on the left (the Screen Inspector, a
            // tab beside the Apple II Screen), the Debugger on the right.
            // The other inspectors are tabs behind the Debugger.
            right      = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right,
                                                     0.50f, nullptr, &centre);
            rightLower = right;
            bottom     = right;
            // The Disk Library stays, a tab behind the Debugger: debugging
            // starts with loading the disk to debug.
            // The Watch window takes the foot of the Debugger's half: its
            // values are read WHILE stepping in the listing above it.
            bottom     = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down,
                                                     0.24f, nullptr, &right);
            rightLower = right;
            // "Basic Dev" (owner, 2026-11-29): the plain Apple II screen on
            // the left — the Beam Inspector and the Page Monitor are tabs
            // behind it, opened when asked for (Grouik keeps his tools as
            // tabs) — the Debugger on the right, the Watch window at its foot.
            showOnly({P::Debugger, P::Watch, P::DiskLibrary});
            if (byUser) monitorArtworkEnabled = false;
            break;
    }
    if (rightLower == 0) rightLower = right;
    if (bottom     == 0) bottom     = rightLower;

    // The screen is always the centre. Its window carries NoMove + a manual
    // title-bar drag; `renderScreenWindow` disables that drag while docked so
    // the two don't fight (a docked window is moved by its tab, not its body).
    ImGui::DockBuilderDockWindow("Apple II Screen", centre);
    // A card's own monitor is a tab beside it, in every preset.
    ImGui::DockBuilderDockWindow("###cardMonitor", centre);

    // Everything below docks by literal title. Panels that are hidden right
    // now still get assigned — the assignment is what makes them open as a
    // tab in the right group later instead of floating over the screen, which
    // is most of the value of doing this at all.
    auto dock = [](const char* title, ImGuiID node) {
        ImGui::DockBuilderDockWindow(title, node);
    };

    switch (preset) {
        case DockLayout::Reset:
            // Desktop reference: screen above keyboard on the left;
            // Drives, Disk Library and Slot Configuration tabbed on the right.
            dock("Drives", right);
            dock("Disk Library", right);
            dock("Slot Configuration", right);
            dock(ICON_FA_KEYBOARD " Apple Keyboard###appleKeyboard", bottom);
            dock(ICON_FA_PRINT " ImageWriter II###imageWriterPanel", right);
            // Hidden tools open as additional right-column tabs.
            dock("Cassette Deck", rightLower);
            dock("Floppy Emu (BMOW)", rightLower);
            dock("Mockingboard (VIA + AY state)", rightLower);
            dock("Mouse Inspector", rightLower);
            dock(pom2::kCrtSettingsWindowName, rightLower);
            dock("Audio Mixer", rightLower);
            dock("Joystick", rightLower);
            dock("Rewind", rightLower);
            dock("Debugger", rightLower);
            dock("Watch", rightLower);
            dock("Screen Inspector", centre);
            break;

        case DockLayout::Emulation:
            focusDefaultDrives_ = true;
            dock("Drives", right);
            dock("Disk Library", right);
            dock("Cassette Deck", right);
            dock("Floppy Emu (BMOW)", right);
            dock("Internal Disks & Media", right);
            dock("Slot Configuration", right);
            dock("Rewind", right);
            // Opened from the View menu, the two debugging panels become
            // tabs — never windows floating over the screen.
            dock("Debugger", right);
            dock("Watch", right);
            dock("Screen Inspector", centre);
            break;

        case DockLayout::Debug:
            dock("Screen Inspector", centre);
            dock("Debugger", right);
            dock("Watch", bottom);
            dock("Disk Library", right);
            dock("Memory Map Grid", right);
            dock("Memory Map Bar", right);
            dock("Mouse Inspector", rightLower);
            dock("No-Slot Clock (Dallas DS1216E)###nsclockPanel", rightLower);
            dock("AI Control (HTTP)", rightLower);
            dock("Memory Map Bar (Horizontal)", bottom);
            break;

    }

    // The tools a preset does not show still get a home, in every preset:
    // opened later from the Tools menu they come up as a tab of the side
    // group instead of a window floating over the Apple's screen. In Basic
    // Dev the Page Monitor and the Memory Viewers are tabs behind the screen
    // (Grouik's arrangement: the Debugger stays in view beside them).
    dock("Memory Heatmap", rightLower ? rightLower : right);
    const ImGuiID toolTabs = preset == DockLayout::Debug ? centre : (rightLower ? rightLower : right);
    dock("PageMonitor", toolTabs);
    for (int i = 0; i < pom2::memview::kViewerCount; ++i) dock(pom2::memview::windowId(i), toolTabs);
    dock("HGR Paint Editor", rightLower ? rightLower : right);
    dock("TextEditor", rightLower ? rightLower : right);
    dock("HGR Sprite Editor", rightLower ? rightLower : right);
    dock("Speaker SFX Editor", rightLower ? rightLower : right);
    dock("AY Keyboard", rightLower ? rightLower : right);

    // Nothing may be left floating over a freshly applied layout. The preset
    // names its own panels; every OTHER panel window ImGui knows — one the
    // user had open, a slot-numbered one whose title is built at run time —
    // becomes a tab of the side group instead. Dialogs are not panels: no
    // title bar, auto-sized, a popup or declared NoDocking, and left alone.
    {
        const ImGuiID fallback = rightLower ? rightLower : centre;
        const ImGuiWindowFlags notAPanel =
            ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Popup | ImGuiWindowFlags_Modal |
            ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_ChildMenu | ImGuiWindowFlags_NoDocking |
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings;
        for (ImGuiWindow* w : GImGui->Windows) {
            if (!w || (w->Flags & notAPanel) || w->DockId != 0 || w->DockNode) continue;
            if (w->Name[0] == '#' || std::strncmp(w->Name, "Debug##", 7) == 0) continue;
            ImGui::DockBuilderDockWindow(w->Name, fallback);
        }
    }

    ImGui::DockBuilderFinish(dockspaceId_);
    // The Debug layout's two working tabs go to the front of their groups.
    // Not here: the tab bars of the nodes just built only exist a frame or
    // two from now (selectDebugTabs, called each frame while this counts).
    debugTabsFrames_ = preset == DockLayout::Debug ? 6 : 0;
    debugTabsInspector_ = false;     // Basic Dev keeps the Apple II Screen in front
}

// ─── Interface appearance ────────────────────────────────────────────────

void MainWindow::applyUiTheme()
{
    pom2::applyTheme(uiAccent_, uiScale_, dpiScale_);
}

void MainWindow::setDpiScale(float s)
{
    // Guard against a windowing system reporting 0 (or something absurd) —
    // a zero scale would collapse every padding to 0 and hide the font.
    dpiScale_ = (s > 0.1f && s < 8.0f) ? s : 1.0f;
    applyUiTheme();
}

// ─── Render passes ───────────────────────────────────────────────────────

// The Apple II screen carries NO capture caption. It used to carry two — a
// "Click to capture the mouse" hint and a how-to-get-out reminder — and both
// existed to paper over the click-to-grab contract that is now gone: a click
// that silently changed what the mouse did had to announce itself, and a user
// who got captured by accident had to be told the way out.
//
// Neither problem exists any more. Capture is entered only by Ctrl+Alt+G or a
// middle click, and each of those is also the way out, so anyone captured got
// there deliberately and already knows the gesture. The standing reminder is
// the status-bar GRAB chip (with a long-lived hint beside it); painting over
// the emulated screen to say the same thing is exactly the clutter the chip
// exists to avoid.

// ─── Kiosk disk selector (gamepad-driven) ───────────────────────────────
//
// A keyboard-free way to flip disks in kiosk mode: Start opens a list of the
// 5.25" images sitting in the same folder as the booted disk (so a game's
// "Side B" is one press away), D-pad/stick move, A mounts the highlighted one
// into the boot Disk II drive (slot 6, drive 1) without rebooting — the
// flip-disk gesture Wings of Fury and friends expect — and B/Start dismiss.

// ─── Joystick / paddles ──────────────────────────────────────────────────

// ─── Abstraction Levels (LLE / HLE) ──────────────────────────────────────
//
// The window is `AbstractionLevels_ImGui` and the catalog of subsystems is
// static data beside it; what lives here is the part only MainWindow can
// answer — which cards are on the bus, and which of them are running their
// real ROM versus a fallback. That distinction is the panel's reason to
// exist: `docs/lle_vs_hle.md` § "Keeping a level once you have it" names
// silent degradation as a structural hole, because every ROM-driven low
// level in POM2 falls back to a working higher one when its dump is absent
// and nothing anywhere says so.

// ─── Disk Library (unified browser: 5.25 / 3.5 / HDV) ───────────────────

// ─── HDV (slot 5) ────────────────────────────────────────────────────────

// ─── //c+ SmartPort 3.5" ─────────────────────────────────────────────────

// ─── Apple //e keyboard (clickable photo) ────────────────────────────────

void MainWindow::render()
{
    powerOnWhenReady();
    if (auto queue = controller->sessionLoadQueue()) queue->process();
    // $POM2_UI_COMMANDS: command-palette ids, ';'-separated, run once a
    // little after start-up — the companion of $POM2_WINDOW_SHOT
    // (WindowCapture.h), so a script can lay the window out before asking
    // for its picture. Frame 30: the dock space exists and has its size.
    {
        static int frame = 0;
        if (++frame == 30) {
            if (const char* list = std::getenv("POM2_UI_COMMANDS")) {
                std::string id;
                for (const char* p = list; ; ++p) {
                    if (*p == ';' || *p == '\0') {
                        if (!id.empty()) runCommand(id);
                        id.clear();
                        if (*p == '\0') break;
                    } else {
                        id.push_back(*p);
                    }
                }
            }
        }
    }
    // Track wallclock between frames so the deck counter / armed pulse /
    // status overlay can age correctly.
    using clock = std::chrono::steady_clock;
    static const auto t0 = clock::now();
    const double now = std::chrono::duration<double>(clock::now() - t0).count();
    const float deltaSeconds = static_cast<float>(std::max(0.0, now - lastFrameTime));
    lastFrameTime = now;
    // The audio device's buffer ladder (AudioBufferPolicy.h): climbs a rung
    // when the host let the device run dry. UI thread, like every other
    // device re-open.
    audioCoordinator_->tick();

    // Screen-widget hover is re-established by renderScreenWindow() further
    // down, if it draws at all. Clearing it here is what makes "the screen
    // window is collapsed / hidden / not reached this frame" mean "the
    // pointer is not the guest's" — a latched `true` would keep feeding the
    // Mouse Card from a widget that is no longer on screen. The game-port
    // poll below runs before renderScreenWindow, so it reads last frame's
    // verdict through its own copy (MousePaddleButtons.h).
    screenHoveredLastFrame_ = screenHovered_;
    screenHovered_ = false;

    // Host cursor over the screen, as decided by the previous frame's
    // renderScreenWindow. Desktop GLFW hides it through ImGui's
    // ImGuiMouseCursor_None; Emscripten's GLFW has no GLFW_CURSOR_HIDDEN,
    // so the browser build sets the canvas' CSS cursor itself — and only on
    // a change, so the page's own styling is left alone otherwise.
#ifdef __EMSCRIPTEN__
    if (hostCursorWanted_ != hostCursorHidden_) {
        EM_ASM({
            var c = Module['canvas'];
            if (c) c.style.cursor = $0 ? "none" : "";
        }, hostCursorWanted_ ? 1 : 0);
        hostCursorHidden_ = hostCursorWanted_;
    }
#endif
    hostCursorWanted_ = false;

    pollJoystickAndPushToMemory(deltaSeconds);

    // Windowed pointer capture needs a Mouse Card on the bus.
    // Every path that can take one away — Slot Configuration, a profile
    // switch, a snapshot restore — unplugs both mouse cards, so
    // releasing here covers all of them at one point instead of chasing
    // each call site. Kiosk deliberately keeps the grab (it is the mode
    // most likely to want it), which is why this sits above the kiosk
    // early-out below.
    if (mouseGrabbed_ && !kiosk_ && !mouseCoordinator_->capture().plugged()) setMouseGrab(false);

    // Decide CPU turbo from disk activity every frame, independent of whether
    // any disk panel window is open (the disk panel defaults to hidden).
    updateAutoTurbo();

    // A program's SmartPort EJECT takes the 3.5" out from here, off the lock.
    serviceGuestEjects();
    persistMediaDiversions();
    renderDiskRefusal();   // any frame, kiosk included: a refusal must be seen

    // Kiosk: only the screen, no chrome. Joystick + auto-turbo above still
    // run so the machine behaves identically; everything else is skipped.
    // F6 hold-to-rewind still works (no toolbar button in kiosk).
    if (kiosk_) {
        renderShortcutHelp();     // dismiss any windowed shortcut modal
        // F6 is inert while the menu has the machine parked: releaseHold →
        // rewindEndAndResume would setMode(Running) behind the overlay.
        driveRewindHold(!diskSwapHold_ && !kioskMenuOpen_ && ImGui::IsKeyDown(ImGuiKey_F6));
        if (!diskSwapHold_) updateKioskMenu();
        renderKiosk();
        renderKioskMenu();         // overlay drawn on top of the screen
        renderDiskSwap();
        // The printer still runs behind the chrome-free screen — without
        // this a //c printing in kiosk mode parked every byte in the card
        // spool forever (unbounded growth, nothing on paper).
        pumpImageWriter();
        pumpMidiOut();             // the Passport MIDI card's music, likewise
        pumpRecording();           // a WAV take keeps reaching its file
        // The panels are not drawn: an open Memory Heatmap would keep every
        // access diverted to its recording for a map nobody sees.
        memHeatmap_->suspend(*controller);
        return;
    }

    renderMenuBar();
    renderOpenUrlPopup();
    // Toolbar must render after the menu bar so we know its height
    // (`ImGui::GetFrameHeight()` reflects the menu bar font size +
    // padding). It's positioned just below — pinned, can't be moved
    // or resized.
    {
        pom2::Toolbar_ImGui::Snapshot tb;
        const auto mode = controller->getMode();
        tb.isRunning          = (mode == EmulationController::Mode::Running);
        tb.cyclesPerFrame     = controller->getCyclesPerFrame();
        // The machine's clock, held at its highest for a second: a Zip
        // Chip (the //c Plus's included) drops to 1 MHz for 52 ms after
        // each slot access, and the label must not flicker with every disk
        // read, nor the toolbar shift (bug hunt 2026-11-25). A clock that
        // stays lower (Esc at reset) shows once the second has passed.
        {
            const double hz = controller->machineCpuClockHz();
            // A new machine starts afresh: a //c Plus's 4 MHz must not linger
            // on the //e it was switched to.
            if (activeProfile != toolbarClockProfile_) {
                toolbarClockProfile_ = activeProfile;
                toolbarClockPeakHz_ = 0.0;
                toolbarClockKept_ = false;
            }
            if (hz >= toolbarClockPeakHz_ || lastFrameTime >= toolbarClockPeakUntil_) {
                toolbarClockPeakHz_ = hz;
                toolbarClockPeakUntil_ = lastFrameTime + 1.0;
            }
            tb.machineCpuHz = toolbarClockPeakHz_;
            // Kept only while the machine still has an accelerator: one
            // unplugged in Slot Config left "1.02 MHz" there for good.
            bool accelerator = false;
            for (const auto& card : slotCards) accelerator = accelerator || card == "transwarp";
            {
                auto state = controller->lockState();
                accelerator = accelerator || state.memory().cpuSocketAccelerator() != nullptr;
            }
            if (!accelerator) toolbarClockKept_ = false;
            tb.keepMachineClock = toolbarClockKept_;
        }
        tb.videoStandard      = controller->getVideoStandard();
        tb.activeProfile      = activeProfile;
        tb.charRomLocale      = charRomLocale;
        auto isMonoHiRes = [](Apple2Display::HiResMode m) {
            return m == Apple2Display::HiResMode::MonoWhite ||
                   m == Apple2Display::HiResMode::MonoGreen ||
                   m == Apple2Display::HiResMode::MonoAmber;
        };
        tb.displayIsMono      = isMonoHiRes(display->getHiResMode());
        tb.audioMuted         = controller->audio().isMasterMuted();
        {
            std::lock_guard<std::mutex> lk(controller->stateMutex());
            tb.rewindEnabled   = controller->rewind().enabled();
            tb.rewindHasFrames = !controller->rewind().empty();
        }

        const auto tr = toolbar->render(tb);
        toolbarClockKept_ = toolbarClockKept_ || tr.machineClockShown;
#ifdef __EMSCRIPTEN__
        auto browserResetBoot = [&]() -> bool {
            if (browserResetBootImage_.empty()) return false;
            std::string err;
            if (insertAndBootImage(browserResetBootImage_, err)) {
                tapeStatusMessage = "Boot: " + browserResetBootImage_;
                tapeStatusUntil = lastFrameTime + 3.0;
            } else {
                tapeStatusMessage = "Boot failed: " + err;
                tapeStatusUntil = lastFrameTime + 5.0;
            }
            return true;
        };
#endif
        if (tr.requestColdBoot) {
#ifdef __EMSCRIPTEN__
            if (!browserResetBoot())
#endif
            controller->coldBoot();
        }
        if (tr.requestSoftReset) {
#ifdef __EMSCRIPTEN__
            if (!browserResetBoot())
#endif
            controller->softReset();
        }
        if (tr.requestHardReset)       controller->hardReset();
        if (tr.requestPauseToggle) {
            toggleMachinePause();
        }
        if (tr.requestStep)            controller->requestStep();
        if (tr.requestScreenshot)      saveScreenshot();
        if (tr.setCyclesPerFrame > 0)
            controller->setCyclesPerFrame(tr.setCyclesPerFrame);
        if (tr.setProfileRequested)    applyProfile(tr.setProfile);
        // Same entry point as F10 and the View menu item, so the three
        // routes into kiosk cannot drift apart.
        if (tr.requestKioskToggle)      toggleKioskMode();
        if (tr.requestMuteToggle)
            controller->audio().setMasterMuted(!controller->audio().isMasterMuted());
        if (tr.requestAbout)            showAbout = true;
        if (tr.requestMonoColorToggle) {
            // Flip color ↔ monochrome, remembering each side's submode so a
            // round-trip restores the user's exact choice. Persisted via the
            // dtor's hi_res_mode write, like the View menu picks.
            const auto curHi = display->getHiResMode();
            if (isMonoHiRes(curHi)) {
                lastMonoHiResMode_ = curHi;
                display->setHiResModeSynced(lastColorHiResMode_);
            } else {
                lastColorHiResMode_ = curHi;
                display->setHiResModeSynced(lastMonoHiResMode_);
            }
            // The Paint editor's canvas goes the same way (not just flips:
            // its own View ▸ Colour may have put it out of step).
            hgrPaintEditor->setColour(isMonoHiRes(curHi));
        }
        if (tr.setCharRomRequested) {
            // Hot swap: Memory::loadCharRom rewrites the csbits table
            // in place; Apple2Display re-reads `mem.charRom()` on every
            // frame so the new glyphs show up at the next render. No
            // cold reset needed.
            // Taken only once loaded: a missing file must not rename the set shown.
            const pom2::CharRomLocale wanted = tr.setCharRomLocale;
            std::string newPath;
            if (wanted == pom2::CharRomLocale::ProfileDefault) {
                // Replay the active profile's probe order (which
                // already lists path candidates resolvable from both
                // repo root and build/, via the SystemProfile config).
                const auto& cfg = pom2::profileConfig(activeProfile);
                for (const auto& p : cfg.charRomProbeOrder) {
                    const std::string r = pom2::resolveCharRomPath(p);
                    if (!r.empty()) { newPath = r; break; }
                }
            } else {
                newPath = pom2::resolveCharRomPath(wanted);
            }
            namespace fs = std::filesystem;
            if (!newPath.empty() && fs::exists(pom2::fsPath(newPath))) {
                // The lock scope ends at `loadCharRom`. `settings->save()`
                // is a write + fsync + rename — hundreds of microseconds to
                // tens of milliseconds — and stateMutex is taken by the CPU
                // worker every 4096-cycle chunk AND by this very thread to
                // paint the next frame, so holding it across the commit
                // freezes machine and window together. Same shape as
                // StorageCoordinator::ejectDiskII: mutate under the lock,
                // persist outside it.
                bool loaded = false;
                {
                    auto st = controller->lockState();
                    loaded = st.memory().loadCharRom(
                        newPath.c_str(), pom2::charRomBank(wanted));
                }
                if (loaded) {
                    charRomLocale = wanted;
                    charRomPath = newPath;
                    settings->setString("char_rom_locale",
                        pom2::charRomLocaleKey(charRomLocale));
                    settings->save();
                    pom2::log().info("CharRom",
                        std::string("Switched to ") + newPath);
                } else {
                    pom2::log().warn("CharRom",
                        std::string("loadCharRom failed for ") + newPath);
                }
            } else {
                pom2::log().warn("CharRom",
                    std::string("Selected ROM missing: ") +
                    (newPath.empty() ? "(no path)" : newPath));
            }
        }

        // Hold-to-rewind from either input source: F6 (works everywhere) or
        // the toolbar's rewind button (held this frame). One edge-tracker.
        driveRewindHold(!diskSwapHold_ && (ImGui::IsKeyDown(ImGuiKey_F6) || tr.requestRewindHeld));
    }
    // After the menu bar + toolbar (both reserve viewport work area), before
    // any dockable window: the DockSpace has to exist when the panels below
    // call Begin(), or their first frame renders undocked.
    renderDockSpace();
    renderScreenWindow();

    // Every panel, in catalog order, each drawn only while it is visible.
    // This was 43 hand-ordered calls — some gated here, most gating
    // themselves, in an order that was the order somebody happened to add
    // them in. What is left around it is the code that is NOT a panel: the
    // modal file dialogs, the printer pump (a side effect that must run
    // whether or not its window is open), the About box, the status bar and
    // the palette overlay, which must stay last so it draws above everything.
    renderPanels(deltaSeconds);
    diskLibrary->renderCatalog([this] {
        std::vector<pom2::DiskLibrary_ImGui::MountedDisk> mounted;
        auto state = controller->lockState();
        for (const auto& disk : pom2::inspector::devices(state, *controller))
            if (disk.loaded()) mounted.push_back({disk.label, disk.path()});
        return mounted;
    });
    servicePendingFujiNetBoot();

    // The printer keeps consuming its card's spool with every window shut —
    // without this a //c printing with the panel closed parked every byte in
    // the spool forever, nothing on paper.
    pumpImageWriter();
    pumpMidiOut();   // the Passport MIDI card plays with the mixer shut too
    pumpRecording(); // and a WAV take keeps reaching its file

    renderTapeFileDialogs();
    renderRomDownloadOffer();
    pom2::renderUnsavedMediaNotice();   // disks the last quit could not save
    renderPasteFileDialog();
    renderSessionFileDialog();
    renderHdvFileDialog();
    renderDiskFileDialog();
    renderDisk35FileDialog();
    renderAboutDialog();
    renderThanksWindow();
    renderSfxEditorWindow();
    renderStatusBar();
    // Last: the palette is an overlay and must draw above every panel.
    renderCommandPalette();
    renderShortcutHelp();
    renderConfigProfileDialog();
    renderDiskSwap();
    // The card shortcut menus' confirmation (a palette row can open it too).
    renderCardShortcutConfirm();
    renderLayoutDialogs();   // View ▸ Layout: save as, rename, delete

    // Hide the host OS cursor whenever the AppleWin HLE firmware is
    // driving a visible emulated cursor AND the host pointer is over the
    // Apple II Screen widget — the two cursors are otherwise stacked and
    // distracting. The ImGui-Glfw backend honours
    // ImGuiMouseCursor_None at EndFrame by calling
    // glfwSetInputMode(GLFW_CURSOR_HIDDEN); on the next frame, leaving
    // it Normal (default ImGuiMouseCursor_Arrow) brings the OS cursor
    // back. Hover, NOT rect containment: the rect is still there when a
    // menu, popup or floating panel covers the screen, and stale when the
    // screen window is hidden, so a rect test hid the host cursor over the
    // rest of the UI. `screenHovered_` is fresh because
    // `renderScreenWindow()` ran earlier this frame.
    const auto mouseInventory = mouseCoordinator_->capture();
    if (mouseInventory.appleWinPlugged && screenHovered_ && !mouseGrabbed_ &&
        mouseInventory.appleWin.mouseOn()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_None);
        hostCursorWanted_ = true;
    }
}
