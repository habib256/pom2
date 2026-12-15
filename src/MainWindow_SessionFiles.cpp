// POM2 — GPL-3.0-or-later
#include "MainWindow.h"
#include "DiskLibrary_ImGui.h"
#include "Version.h"
#include "SessionFiles.h"
#include "ProgramLoad.h"
#include "Logger.h"
#include "PersistentFs.h"
#include "InputRecording.h"
#include "NativeFileDialog.h"
#include "ResourcePaths.h"
#include "SessionMachine.h"
#include "SessionLoadQueue.h"
#include "SlotConfigurationCoordinator.h"
#include "StorageCoordinator.h"
#include "DevicePanelCoordinator.h"
#include "AiControlServer.h"
#include "DiskController_ImGui.h"
#include "Debugger_ImGui.h"
#include "LeChatMauveCard.h"
#include "CardVideoSource.h"
#include "MidiOutputCoordinator.h"
#include "Mockingboard.h"
#include "PassportMidiCard.h"   // MidiOutByte: the bytes drained and not yet sent
#include "PhasorCard.h"
#include "EchoPlusCard.h"
#include "EchoPlusTMS5220Card.h"
#include "SamCard.h"
#include "AlfMusicCard.h"
#include "PorteParoleCard.h"
#include "PrinterSoundDevice.h"
#include "Settings.h"
#include "Apple2Display.h"
#include "AudioCoordinator.h"
#include "FujiNetCard.h"
#include "NetworkCardSettings.h"
#include "NetworkCoordinator.h"
#include "SuperSerialCard.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include <GLFW/glfw3.h>
#include "BrowserFiles.h"
#include "EmulationController.h"
#include "imgui.h"
#include "IconsFontAwesome6.h"
#include "Utf8Path.h"
#include <cstdio>
#include <ctime>
#include <filesystem>

void MainWindow::holdBrowserSession()
{
#ifdef __EMSCRIPTEN__
    browserSession_.initializeWithoutRestore();
#endif
}
void MainWindow::restoreBrowserSession()
{
#ifdef __EMSCRIPTEN__
    browserSession_.initialize(*controller);
    if (!pom2::persistentStoreAvailable()) {
        tapeStatusMessage = "This browser's storage is unavailable: nothing is saved in this visit.";
        tapeStatusUntil = lastFrameTime + 15.0;
    } else if (!browserSession_.error().empty()) {
        tapeStatusMessage = "Automatic resume failed: " + browserSession_.error();
        tapeStatusUntil = lastFrameTime + 15.0;
    }
#endif
}
void MainWindow::checkpointBrowserSession(bool running)
{
#ifdef __EMSCRIPTEN__
    browserSession_.checkpoint(*controller, running);
#else
    (void)running;
#endif
}
void MainWindow::renderBrowserSessionMenu()
{
#ifdef __EMSCRIPTEN__
    if (!ImGui::BeginMenu(ICON_FA_CLOCK_ROTATE_LEFT "  Automatic resume")) return;
    bool enabled = browserSession_.enabled();
    if (ImGui::MenuItem(ICON_FA_ROTATE "  Resume this machine on reload", nullptr, &enabled))
        browserSession_.setEnabled(*controller, enabled);
    ImGui::TextWrapped("Checkpoints every 10 seconds and when leaving the tab. Saves the supported machine configuration and media; network and serial cards resume unplugged. Restored writable floppy changes stay in the session.");
    if (!pom2::persistentStoreAvailable())
        ImGui::TextWrapped("This browser's storage did not answer: nothing is saved in this visit.");
    if (browserSession_.suspended()) {
        ImGui::TextWrapped("Checkpointing suspended: %s", browserSession_.error().c_str());
        if (ImGui::MenuItem("Retry with current configuration")) browserSession_.setEnabled(*controller, true);
    }
    ImGui::EndMenu();
#endif
}

void MainWindow::renderSessionFileDialog()
{
    pollInputRecording();
#ifdef __EMSCRIPTEN__
    if (const auto file = pom2::takeBrowserFile()) {
        if (file->kind == pom2::BrowserFileKind::DiskFile) {
            diskLibrary->receiveCatalogImport(file->path, file->error);
        } else if (!file->error.empty()) {
            tapeStatusMessage = file->error;
            tapeStatusUntil = lastFrameTime + 10.0;
        } else if (!file->path.empty()) {
            if (file->kind == pom2::BrowserFileKind::Text) pasteDialogPath = file->path;
            else if (file->kind == pom2::BrowserFileKind::Disk) {
                bool ok = false;
                std::string error;
                if (browserDiskProfile_ != activeProfile) {
                    error = "Machine changed. Import the disk again.";
                } else if (browserDiskTargetsDrive_) {
                    ok = insertDriveRackImage(browserDiskTarget_, file->path);
                    if (!ok) error = tapeStatusMessage;
                } else {
                    ok = insertAndBootImage(file->path, error);
                }
                tapeStatusMessage = ok ? (browserDiskTargetsDrive_ ? "Disk imported into drive." : "Disk imported and booted.")
                                       : "Disk import failed: " + error;
                // insertDriveRackImage has already explained its own refusal.
                if (!ok && !browserDiskTargetsDrive_) showDiskRefusal(file->path, error);
                tapeStatusUntil = lastFrameTime + (ok ? 5.0 : 10.0);
                // Keep the unique MEMFS file: normal media write-back and session
                // capture use it. The original local file is never modified.
            } else {
                std::string error;
                const bool ok = pom2::loadSessionFile(*controller, file->path, error);
                tapeStatusMessage = ok ? "Session imported." : "Session failed: " + error;
                tapeStatusUntil = lastFrameTime + (ok ? 5.0 : 10.0);
                std::error_code rmEc;
                std::filesystem::remove(pom2::fsPath(file->path), rmEc);
            }
        }
    }
#endif
    if (const auto picked = sessionFilePicker_.render()) {
        std::string error;
        std::vector<std::string> kept;
        bool ok = false;
        bool nameTaken = false;
        if (picked->save) {
            pom2::SessionSaveOptions save;
            save.debugger = true;              // breakpoints, watches, files
#ifndef __EMSCRIPTEN__
            // (A browser's paths are its own MEMFS: nothing to reopen there.)
            save.recordPaths = picked->recordPaths;
            save.replaceExisting = picked->replaceExisting;
#endif
            ok = pom2::saveSessionFile(*controller, picked->path, error, save, &nameTaken);
        } else {
            // Restore and reopen are one gesture: the machine held between.
            pom2::MachineHold hold(*controller);
            if (picked->reopenDisks) hold.engage();
            std::vector<pom2::SessionHostPath> recorded;
            pom2::SessionLoadOptions load;
            load.recordedPaths    = &recorded;
            load.debugger         = picked->replaceDebugger ? pom2::DebuggerRestore::Replace
                                                            : pom2::DebuggerRestore::Auto;
            load.notes            = &kept;
            load.anchorQuickSlots = true;
            pom2::SessionRunState saved = pom2::SessionRunState::NotRecorded;
            load.runState         = &saved;
            ok = pom2::loadSessionFile(*controller, picked->path, error, load);
            if (ok && picked->reopenDisks)
                (void)pom2::reopenSessionDisks(*controller, recorded, {}, kept);
            // Saved stopped comes back stopped, saved running comes back
            // running (an older session leaves the mode as it was) — once
            // the disks are back, the hold still in place.
            if (ok && saved != pom2::SessionRunState::NotRecorded)
                hold.settle(saved == pom2::SessionRunState::Running);
            if (ok && saved == pom2::SessionRunState::Stopped)
                kept.push_back("saved stopped: the machine stays stopped at its PC (Run to go on)");
        }
#ifdef __EMSCRIPTEN__
        if (ok && picked->save)
            ok = pom2::downloadBrowserFile(picked->path, "session.pom2session", error);
        if (ok) { std::error_code rmEc; std::filesystem::remove(pom2::fsPath(picked->path), rmEc); }
#endif
        sessionFilePicker_.complete(ok, error, nameTaken);
#ifdef __EMSCRIPTEN__
        tapeStatusMessage = ok ? "Session download started." : "Session failed: " + error;
#else
        tapeStatusMessage = ok ? (picked->save ? "Session saved: " : "Session loaded: ") + picked->path
                               : "Session failed: " + error;
#endif
        // A recorded disk that could not be reopened (its drive kept the
        // session's copy), the debugger kept or restored — said, not silently.
        for (const auto& note : kept) {
            pom2::log().warn("Session", note);
            tapeStatusMessage += "\n" + note;
        }
        tapeStatusUntil = lastFrameTime + (ok && kept.empty() ? 5.0 : 10.0);
    }
}

#ifdef __EMSCRIPTEN__
void MainWindow::chooseBrowserDisk(const pom2::DrivePicture* target)
{
    if (!pom2::chooseBrowserFile(pom2::BrowserFileKind::Disk)) return;
    browserDiskTargetsDrive_ = target != nullptr;
    if (target) browserDiskTarget_ = *target;
    browserDiskProfile_ = activeProfile;
}
#endif


void MainWindow::initializeSessionLoader()
{
    auto queue = std::make_shared<pom2::SessionLoadQueue>(
        [this](const pom2::SessionArchive& session, std::string& error) {
            return reconstructSessionMachine(session, error);
        },
        // `--session-load s --mount sNdM:x` / POST /program/load's "mount": the
        // drive rack's own mount (StorageCoordinator: two-phase read, notch,
        // write policy), in command-line order after the restore. The medium
        // it replaces is the session's detached copy, which every eject path
        // drops without a write (DiskImage::saveDirty, Block512Backing /
        // Disk35Image::takeWriteBack all return early on a session medium).
        // Slot 0 is the //c Plus's on-board Sony drives: their own mount
        // (StorageCoordinator::mountDisk35 → EmulationController::mount35,
        // which pulses the disk-change line as a GUI swap does).
        [this](int slot, int drive, const std::string& path, std::string& error) {
            return slot == 0 ? mountOnboard35(drive, path, error)
                             : mountIntoDrive(slot, drive, path, error);
        });
    // The Debugger window's half of a session (SessionDebugger.h).
    pom2::SessionLoadQueue::DebuggerUi ui;
    ui.capture    = [this](bool withPaths) { return debuggerPanel->sessionUi(withPaths); };
    ui.holdsState = [this] { return debuggerPanel->sessionUiHoldsState(); };
    ui.apply      = [this](const pom2::SessionDebuggerUi& state, bool replace,
                           std::vector<std::string>& notes) {
        debuggerPanel->applySessionUi(state, replace, notes);
    };
    queue->setDebuggerUi(std::move(ui));
    controller->setSessionLoadQueue(std::move(queue));
}

// Quick save / quick load (QuickSlots.h): Ctrl+Alt(+Shift)+digit, the File
// menu, the palette, the Debugger's "Save state here". The status line says
// what happened — the slot, the time, the size, or why not.
void MainWindow::runQuickSlot(pom2::QuickSlots::Action action, int slot)
{
#ifdef __EMSCRIPTEN__
    (void)action; (void)slot;
    tapeStatusMessage = "Quick save is a desktop feature; the browser has File > Automatic resume.";
    tapeStatusUntil = lastFrameTime + 6.0;
#else
    const auto result = quickSlots_.run(*controller, action, slot, sessionFilePicker_.recordPaths());
    if (result.ok) pom2::log().info("Session", result.message);
    else           pom2::log().warn("Session", result.message);
    tapeStatusMessage = result.message;
    tapeStatusUntil = lastFrameTime + (result.ok ? 6.0 : 10.0);
#endif
}
bool MainWindow::reconstructSessionMachine(const pom2::SessionArchive& session, std::string& error)
{
    // The host synth heard the timeline being left: a held note would hang
    // for ever and a half-sent SysEx would be completed by bytes of another
    // moment. All notes off, and what was drained and not yet sent is dropped
    // (owner, 2026-11-29). Before the load, so it is done whichever way the
    // load goes; a refused load costs a silence.
    if (midiOut_) { midiBytes_.clear(); midiOut_->silence(); }
    const auto previousMix = audioCoordinator_->captureMixerCards();
    pom2::SessionMachineHooks hooks;
    hooks.detach = [this](const pom2::StateAccess&) {
        aiServer->detach();
        unregisterAllAudioSources();
        diskPanels.clear(); diskPanel = nullptr;
        display->setChatMauveCard(nullptr); clearCardVideoSources();
    };
    hooks.publish = [this, &previousMix](const pom2::StateAccess& state, pom2::SystemProfile profile) {
        activeProfile = profile; sessionMachineActive_ = true;
        const auto& cfg = pom2::profileConfig(profile);
        display->setAuxMemory(cfg.iieMode ? state.memory().auxData() : nullptr);
        const auto live = slotConfigCoordinator_->captureLive(state.memory().slotBus());
        for (int i = 1; i <= 7; ++i) {
            slotCards[i] = live.keys[i];
            auto* card = state.memory().slotBus().peripheral(i);
            if (!card) continue;
            auto mix = [&](auto* audioCard, pom2::AudioCoordinator::CardKind kind, float gain) {
                auto policy = audioCoordinator_->restoreCardSettings(*settings, kind, i, gain);
                for (const auto& old : previousMix) if (old.slot == i && old.kind == kind) {
                    policy.volume = old.volume; policy.muted = old.muted; break;
                }
                audioCard->setVolume(policy.volume); audioCard->setMuted(policy.muted);
            };
            using Kind = pom2::AudioCoordinator::CardKind;
            if (auto* a = dynamic_cast<MockingboardCard*>(card)) mix(a, Kind::Mockingboard, 0.35f);
            if (auto* a = dynamic_cast<PhasorCard*>(card)) mix(a, Kind::Phasor, 0.5f);
            if (auto* a = dynamic_cast<EchoPlusCard*>(card)) mix(a, Kind::EchoPlus, 0.7f);
            if (auto* a = dynamic_cast<EchoPlusTMS5220Card*>(card)) mix(a, Kind::EchoPlusTms5220, 0.7f);
            if (auto* a = dynamic_cast<pom2::SamCard*>(card)) mix(a, Kind::Sam, 0.7f);
            if (auto* a = dynamic_cast<pom2::PorteParoleCard*>(card)) mix(a, Kind::PorteParole, 0.7f);
            if (auto* a = dynamic_cast<pom2::AlfMusicCard*>(card)) mix(a, Kind::Alf, 0.5f);
            if (card->audioSource()) registerAudioSource(card->audioSource());
            if (live.keys[i] == "diskii") {
                diskPanels.push_back(std::make_unique<pom2::DiskController_ImGui>());
                if (!diskPanel) diskPanel = diskPanels.front().get();
            }
            if (auto* rgb = dynamic_cast<LeChatMauveCard*>(card)) {
                // A display preference, not machine state: the session builds
                // the card without it (bug hunt 2026-11-18). The Video-7's
                // text colour is its DIP switches, and travels in the
                // session's identity since 2026-11-30.
                if (settings)
                    rgb->setInvertBit7(settings->getBool("chatmauve_invert_bit7", false));
                display->setChatMauveCard(rgb);
            }
            // A card with a picture of its own (Videoterm, UltraTerm, VidHD,
            // E-Z Color): the same display seam Slot Config wires.
            if (auto* video = dynamic_cast<pom2::CardVideoSource*>(card))
                plugCardVideoSource(video, i, live.keys[i].c_str());
            // A network or serial card's host side, from the settings as Slot
            // Config gives it (NetworkCardSettings.h) — never the session's,
            // which carries none. Links and listeners start once the lock is
            // released, below: the guest found the cable pulled, and this is
            // the host plugging it back in.
            if (auto* u1 = dynamic_cast<pom2::UthernetCard*>(card)) pom2::configureUthernet(*u1, *settings);
            if (auto* u2 = dynamic_cast<pom2::UthernetIICard*>(card)) pom2::configureUthernetII(*u2, *settings);
            if (auto* fn = dynamic_cast<pom2::FujiNetCard*>(card)) {
                if (pom2::configureFujiNet(*fn, *settings, i)) pendingFujiNetSlots_.push_back(i);
                networkCoordinator_->setHelperPath(
                    settings->getString("fujinet_helper_path" + std::string("_slot") + std::to_string(i), ""));
            }
            if (auto* ssc = dynamic_cast<SuperSerialCard*>(card))
                if (const auto port = pom2::superSerialListener(*settings, i, ssc == primarySerialCard()))
                    pendingSscListeners_.push_back({i, *port});
        }
        registerAudioSource(printerSound.get());
        slotConfigCoordinator_->draft() = live.keys;
        slotDraftInited_ = true; ramWorksDraft_ = -1; chatMauveVariantDraft_.clear();
        videotermRomDraft_ = {};
        ++mediaPanelSeedGen_;
        storageCoordinator_->clearAutoProvisioned();
        diskSavedCyclesPerFrame = cfg.defaultCyclesPerFrame;
        romLoaded_ = true; romStatus = "Firmware restored from session";
        romPath.clear(); charRomPath.clear();
        aiServer->attach(controller.get(), display.get(), primaryDiskII(), primaryHdvCard());
        aiServer->setProfileLabel(std::string(cfg.displayName));
        if (window) {
            std::string title = "POM2 " POM2_VERSION_STRING " — "; title.append(cfg.displayName);
            glfwSetWindowTitle(window, title.c_str());
        }
    };
    const bool ok = pom2::reconstructSession(*controller, session, error, hooks);
    if (ok) sessionMachineActive_ = true;
    // The publish hook queued them under the lock; a TCP listen, a tty open
    // or a VSDrive host start may block, so never there.
    (void)startDeferredFujiNetLinks();
    startDeferredSscListeners();
    return ok;
}

// The cross-development loop's debugger half (`--symbols`, `--source-map`,
// `--break`): the files an assembler wrote next to the binary, loaded before
// the first frame on the thread that draws the Debugger. Symbols first, so an
// ACME report's `!pseudopc` blocks that name a label resolve.
bool MainWindow::prepareDebuggerFromCli(const std::string& symbols, const std::string& sourceMap,
                                        bool openPanel, std::string& error)
{
    bool ok = true;
    if (!symbols.empty() && !debuggerPanel->loadSymbolFile(symbols)) {
        error = "--symbols " + symbols + ": " + debuggerPanel->symbolStatus();
        ok = false;
    }
    if (!sourceMap.empty() && !debuggerPanel->loadSourceMapFile(sourceMap)) {
        if (!error.empty()) error += "; ";
        error += "--source-map " + sourceMap + ": " + debuggerPanel->sourceStatus();
        ok = false;
    }
    // A session's recorded files never replace the ones named here.
    debuggerPanel->pinCommandLineFiles(!symbols.empty(), !sourceMap.empty());
    if (openPanel) show(pom2::PanelId::Debugger) = true;
    return ok;
}

// ── Host input recording (File menu) ───────────────────────────────────
// Record starts at once; Stop saves at once, into <user data>/recordings/,
// named by the date — no dialog between the user and the machine. Play
// picks a .pom2rec (or drop one on the window). The status bar shows REC /
// PLAY while one runs; the outcome goes to the status line.
// (A recording still running at quit is saved there too: main.cpp.)
namespace {
std::string newRecordingPath() { return pom2::newInputRecordingPath(); }
} // namespace

void MainWindow::renderInputRecordingMenu()
{
#ifndef __EMSCRIPTEN__
    const auto mode = controller->inputJournalMode();
    if (mode == EmulationController::InputJournalMode::Recording) {
        if (ImGui::MenuItem(ICON_FA_STOP "  Stop recording input")) {
            std::string why, error;
            std::string path = newRecordingPath();
            const bool ok = pom2::saveNewInputRecording(*controller, path, why, error);
            tapeStatusMessage = ok ? "Recording saved: " + path : "Recording not saved: " + error;
            tapeStatusUntil = lastFrameTime + (ok ? 8.0 : 10.0);
        }
    } else if (mode == EmulationController::InputJournalMode::Playing) {
        if (ImGui::MenuItem(ICON_FA_STOP "  Stop playing the recording")) {
            auto st = controller->lockState();
            controller->endInputJournalLocked("stopped by the user");
        }
    } else {
        if (controller->inputRecordingEndedWaiting() &&
            ImGui::MenuItem(ICON_FA_FLOPPY_DISK "  Save the last recording")) {
            std::string why, error;
            std::string path = newRecordingPath();
            const bool ok = pom2::saveNewInputRecording(*controller, path, why, error);
            tapeStatusMessage = ok ? "Recording saved: " + path : "Recording not saved: " + error;
            tapeStatusUntil = lastFrameTime + (ok ? 8.0 : 10.0);
        }
        const char* refusal = nullptr;
        { auto st = controller->lockState(); refusal = controller->inputRecordingRefusalLocked(); }
        ImGui::BeginDisabled(refusal != nullptr);
        if (ImGui::MenuItem(ICON_FA_CIRCLE "  Record input")) {
            std::string error;
            if (!pom2::startInputRecording(*controller, error)) {
                tapeStatusMessage = "Recording not started: " + error;
                tapeStatusUntil = lastFrameTime + 10.0;
            }
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", refusal ? refusal
                : "Record every key, paste, joystick and mouse input, with the machine as it\n"
                  "stands now: played back, it re-runs this session exactly, and checks it.\n"
                  "For a bug report that reproduces itself, or a test made by playing.");
        if (ImGui::MenuItem(ICON_FA_PLAY "  Play a recording...")) {
            std::string picked;
            if (pom2::nativeFileDialogAvailable() &&
                pom2::nativeFileDialog(false, "Play a recording", "pom2rec",
                                       (pom2::userDataDir() / "recordings").u8string(), "", picked)
                    == pom2::FileDialogResult::Selected)
                (void)playInputRecordingFile(picked);
        }
    }
#endif
}

bool MainWindow::playInputRecordingFile(const std::string& path)
{
    std::string error;
    const bool ok = pom2::playInputRecording(*controller, path, error);
    tapeStatusMessage = ok ? "Playing " + std::filesystem::u8path(path).filename().u8string()
                           : "Recording not played: " + error;
    tapeStatusUntil = lastFrameTime + (ok ? 5.0 : 10.0);
    return ok;
}

void MainWindow::pollInputRecording()
{
    // A recording that ended by itself (a disk change, bytes from a peer…)
    // is saved at once: what it holds up to there is good. One a save could
    // not write is held: File > Save the last recording, not every frame.
    if (controller->inputRecordingEndedWaiting() && !controller->inputRecordingHeld() &&
        controller->inputJournalMode() == EmulationController::InputJournalMode::Off) {
        std::string why, error;
        std::string path = newRecordingPath();
        const bool ok = pom2::saveNewInputRecording(*controller, path, why, error);
        tapeStatusMessage = ok ? "Recording ended (" + why + "), saved: " + path
                               : "Recording not saved: " + error;
        tapeStatusUntil = lastFrameTime + 12.0;
    }
    // A playback's outcome, once.
    if (controller->inputJournalMode() == EmulationController::InputJournalMode::Off) {
        const std::string status = controller->inputJournalStatus();
        if (status != inputRecordingStatusShown_ && status.rfind("Playback ended", 0) == 0) {
            tapeStatusMessage = status;
            tapeStatusUntil = lastFrameTime + 12.0;
        }
        inputRecordingStatusShown_ = status;
    }
}

