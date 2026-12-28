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
#include "diskcommander/DiskCommander_ImGui.h"
#include "NetworkCardSettings.h"
#include "ThanksPictures.h"
#include "SessionLoadQueue.h"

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
#include "imgui.h"


// Heavy headers — pulled here so MainWindow.h can stay forward-declared.
// Touch any of these only recompiles the MainWindow_*.cpp TUs, not every
// file that includes MainWindow.h.
#include "AiControlServer.h"
#include "cassettedeck/CassetteDeck_ImGui.h"
#include "Rewind_ImGui.h"
#include "FujiNetCardFactory.h"
#include "imagewriter/ImageWriter_ImGui.h"
#include "romstatus/RomStatus_ImGui.h"
#include "AbstractionLevels_ImGui.h"
#include "Keyboard_ImGui.h"
#include "Disk35Controller_ImGui.h"
#include "DiskController_ImGui.h"
#include "disklibrary/DiskLibrary_ImGui.h"
#include "ProgramLoad.h"
#include "EmulationController.h"
#include "HdvController_ImGui.h"
#include "JoystickInput.h"
#include "joystickpanel/JoystickPanel_ImGui.h"
#include "Logger.h"
#include "debugger/Debugger_ImGui.h"
#include "screeninspector/ScreenInspector_ImGui.h"
#include "memoryheatmap/MemoryHeatmap_ImGui.h"
#include "HgrPaintEditor.h"     // portable hgrpaint/ editor (shared with POM1)
#include "PageMonitorView.h"    // Tools > Page Inspector (MainWindow_PageMonitor.cpp)
#include "textpaint/TextEditor.h"   // Tools > Text Editor (MainWindow_TextEditor.cpp)
#include "HgrSpriteEditor.h"    // portable hgrsprite/ editor (same host seam)
#include "Pom2HgrPaintHost.h"
#include "Pom2SfxHost.h"
#include "sfxbeep/SfxEditor.h"
#include "Pom2AyKeysHost.h"
#include "adtpro/AdtProServer_ImGui.h"   // Tools > ADTPro Server (MainWindow_AdtPro.cpp)
#include "aykeys/AyKeysEditor.h"
#include "MouseCoordinator.h"
#include "NetworkCoordinator.h"
#include "AudioCoordinator.h"
#include "DevicePanelCoordinator.h"
#include "SlotCardFactory.h"
#include "DebugCoordinator.h"
#include "SlotConfigurationCoordinator.h"
#include "SlotProvisioningCoordinator.h"
#include "SlotRebuildCoordinator.h"
#include "StorageCoordinator.h"
#include "PrinterCoordinator.h"
#include "PrinterMechanism.h"
#include "MidiOutputCoordinator.h"
#include "AyMusicExport.h"
#include "WavRecorder.h"
#include "CrtEffectStack.h"
#include "CrtPresets.h"
#include "crtsettings/CrtSettings_ImGui.h"
#include "Voxel3DRenderer.h"
#include "CffaCard.h"
#include "ProDOSHardDiskCard.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "FloppyEmuDevice.h"
#include "FloppyEmu_ImGui.h"
#include "PrinterHistory.h"
#include "PrinterSoundDevice.h"
#include "SerialPanelState.h"
#include "toolbar/Toolbar_ImGui.h"
#include "commandpalette/CommandPalette_ImGui.h"
#include "UnsavedMediaNotice_ImGui.h"

#include "Utf8Path.h"
#include <memory>
#include <string>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>      // EM_ASM: hide the canvas cursor (render())
#endif

#include <algorithm>
#include <mutex>
#include <chrono>
#include <cstdlib>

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
      diskLibrary    (createDiskLibrary()),
      diskCommander_ (createDiskCommander()),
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
                      std::lock_guard<pom2::StateMutex> lk(controller->stateMutex());
                      controller->rewind().clear();
                      // A recording of host input cannot follow its cards out.
                      controller->endInputJournalLocked("the machine's cards were changed");
                      stopAyCaptureForRebuild(controller->memory());   // the take lives in the card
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
      serialPanel_   (std::make_unique<pom2::SerialPanelState>()),
      aiServer       (std::make_unique<pom2::AiControlServer>()),
      aiPortInput    (pom2::AiControlServer::kDefaultPort),
      charRomLocale  (pom2::CharRomLocale::ProfileDefault),
      activeProfile  (pom2::SystemProfile::AppleIIPlus)
{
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

    // The detected firmware determines the first slot plan. Restore media
    // before cold boot, then resolve the saved profile before starting the CPU.
    const auto probed = loadStartupFirmware(forceIIPlus);
    restoreStartupAudio();
    configureStartupSlots(probed);
    restoreStartupSettings();
    restoreSony35Media();
    controller->coldBoot();
    initializeControlServer();
    restoreStartupProfile(probed, forceIIPlus);
    applyStartupMachineSettings();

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
    {
        // The guest may not LISTEN on the port the server took (bug hunt 2026-12-09).
        auto st = controller->lockState();
        pom2::reserveOwnListenerPort(st.memory().slotBus(), pom2::AiControlServer::lastListenPort().load());
    }
    pom2::log().info("CLI", "AI control listening on 127.0.0.1:" +
                              std::to_string(port));
    aiControlFromCliOnly_ = true;
    return true;
}

MainWindow::~MainWindow()
{
    stopMachineForShutdown();
    saveAudioTakesAtQuit();
    saveMidiTakeAtQuit();

    // All cards must still be attached when we flush their media.
    std::string error;
    if (!flushSlotMedia(error))
        pom2::log().error("Disk", "save-on-shutdown failed: " + error);
    if (!savedForSessionEnd_) finishPrinterAtQuit();   // else done, and the printer detached

    // Stopping the CPU leaves the audio callback running. Detach its raw
    // pointers before any source owned by the window can be destroyed.
    unregisterAllAudioSources();
    releaseToolTextures();

    // A firmware eject can queue a 3.5" write. Wait without stateMutex
    // (the queue needs it) before persisting the resulting media paths.
    controller->drainDeferredWriteBacks();
    persistSession(/*flushMedia=*/false);
    releaseWindowTextures();
}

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

    pollHostModifiers();
    pollJoystickAndPushToMemory(deltaSeconds);

    // Windowed pointer capture needs a Mouse Card on the bus.
    // Every path that can take one away — Slot Configuration, a profile
    // switch, a snapshot restore — unplugs both mouse cards, so
    // releasing here covers all of them at one point instead of chasing
    // each call site. Kiosk deliberately keeps the grab (it is the mode
    // most likely to want it), which is why this sits above the kiosk
    // early-out below.
    if (mouseGrabbed_ && !kioskMode() && !mouseCoordinator_->capture().plugged()) setMouseGrab(false);

    // Decide CPU turbo from disk activity every frame, independent of whether
    // any disk panel window is open (the disk panel defaults to hidden).
    updateAutoTurbo();

    // A program's SmartPort EJECT takes the 3.5" out from here, off the lock.
    serviceGuestEjects();
    persistMediaDiversions();
    pollRebuiltDisks();
    renderDiskRefusal();   // any frame, kiosk included: a refusal must be seen
    // A ROM download that ends while kiosk is on starts the machine too: it
    // used to be taken only by renderRomDownloadOffer, below the kiosk
    // early-out, so the kiosk screen kept "needs a system ROM" until the user
    // left kiosk. The offer modal itself stays GUI-only; its own poll then
    // finds nothing (the outcome is taken once). Nothing here writes settings
    // a --kiosk launch forbids: the profile it restores is not persisted
    // (restoringSavedProfile_, and the store is read-only anyway). Locking is
    // the GUI's: the main ROM staged unlocked, the profile switch with its one
    // documented exception (ProfileSwitch.cpp).
    finishRomDownload();

    // Kiosk: only the screen, no chrome. Joystick + auto-turbo above still
    // run so the machine behaves identically; everything else is skipped.
    // F6 hold-to-rewind still works (no toolbar button in kiosk).
    if (kioskMode()) {
        renderShortcutHelp();     // dismiss any windowed shortcut modal
        // F6 is inert while the menu has the machine parked: releaseHold →
        // rewindEndAndResume would setMode(Running) behind the overlay.
        driveRewindHold(!diskSwapHold_ && !kiosk_.open() && ImGui::IsKeyDown(ImGuiKey_F6));
        if (!diskSwapHold_) updateKioskMenu();
        renderKiosk();
        kiosk_.draw();         // overlay drawn on top of the screen
        renderDiskSwap();
        // The printer still runs behind the chrome-free screen — without
        // this a //c printing in kiosk mode parked every byte in the card
        // spool forever (unbounded growth, nothing on paper).
        pumpImageWriter();
        pumpMidiOut();             // the Passport MIDI card's music, likewise
        pumpRecording();           // a WAV take keeps reaching its file
        tickAdtProServer();        // the ADTPro window's one button and events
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
    renderToolbar();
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
    diskCommander_->render();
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
