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

// MainWindow_MiscPanels — the ImGui bodies for the memory viewer, the
// cassette deck, the HGR/DHGR paint and sprite editors, and the rewind
// timeline. Moved out of MainWindow.cpp verbatim. (The keyboard and welcome
// panels stay in MainWindow.cpp: they load a texture via the stb_image
// instance defined there under STB_IMAGE_STATIC, whose symbols are internal
// to that translation unit.)

#include "FilePathPicker.h"
#include "MainWindow.h"
#include "Ccs7710Card.h"
#include "Dan2Card.h"
#include "DevicePanelCoordinator.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "MouseCoordinator.h"
#include "PrinterCoordinator.h"
#include "SmartPortCard.h"
#include "SlotBus.h"
#include "SuperSerialCard.h"
#include "StorageCoordinator.h"

// stb_image is bundled (single-header public-domain JPEG/PNG decoder) solely
// for the About-dialog Apple ][+ photo and the //e keyboard photo — both
// loaded from this file, which is why the implementation macro lives here and
// nowhere else. STB_IMAGE_STATIC keeps the unused entry points internal; the
// resulting -Wunused-function noise is suppressed locally rather than by
// tagging the third-party header.
// UTF-8 file names on Windows too (Utf8Path.h): stb converts them to UTF-16.
#define STBI_WINDOWS_UTF8
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "stb_image.h"
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic pop
#endif

#include "AbstractionLevels_ImGui.h"
#include "CassetteDevice.h"
#include "IconsFontAwesome6.h"
#include "Keyboard_ImGui.h"
#include "KeyboardSkin.h"
#include "AppleIIeKeyboardLayout.h"
#include "Pom2GL.h"
#include "Pom2Theme.h"
#include "ResourcePaths.h"
#include "KeyChord.h"
#include "Settings.h"
#include "SettingRebuild.h"
#include "SystemProfile.h"
#include "Version.h"
#include "DebugCoordinator.h"
#include "Debugger_ImGui.h"
#include "EmulationController.h"

#include "CassetteDeck_ImGui.h"
#include "CassetteDevice.h"
#include "MemoryViewer_ImGui.h"
#include "Pom2HgrPaintHost.h"
#include "hgrpaint/FontLibrary.h"          // isFontFileName: the font drop
#include "hgrpaint/HgrPaintEditor.h"
#include "hgrsprite/HgrSpriteEditor.h"
#include "Rewind_ImGui.h"
#include "Settings.h"

#include "imgui.h"
#include "Utf8Path.h"
#include <GLFW/glfw3.h>                      // glfwGetCursorPos: where a font picture lands
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <system_error>

void MainWindow::applyFirmwareToggle(const char* key, const char* value)
{
    if (pom2::applySettingWithRebuild(
            *settings, key, value,
            [this] { return restartEmulationFromSettings(); })) {
        if (!settingsReadOnly()) (void)settings->save();
        return;
    }
    tapeStatusMessage = std::string("Could not rebuild the machine with ") + key +
                        " = " + value + " — kept the previous configuration.";
    tapeStatusUntil = lastFrameTime + 6.0;
    pom2::log().warn("Abstraction", tapeStatusMessage);
}

void MainWindow::renderMemoryViewerWindow()
{
    // The whole body — the eight windows, the ONE locked copy they share,
    // and what they ask of the machine applied after the lock is released —
    // belongs to DebugCoordinator. The ordering is the reason it is one
    // unit: the write sink re-takes stateMutex to push each poke through
    // Memory::memWrite like a CPU store, and that mutex is non-recursive.
    // The Debugger lends its labels, its Go to parser and its menu actions.
    debugCoordinator_->renderMemoryViewers(*debuggerPanel);
}

// ─── Cassette deck ───────────────────────────────────────────────────────

void MainWindow::renderCassetteDeckWindow(float deltaSeconds)
{
    if (!show(pom2::PanelId::Cassette)) return;

    // Build the deck snapshot under stateMutex — cheap enough that holding
    // the emul lock for the time it takes to copy a dozen scalars is fine.
    pom2::CassetteDeck_ImGui::DeckSnapshot snap;
    {
        std::lock_guard<std::mutex> lk(controller->stateMutex());
        const CassetteDevice& d = controller->cassette();
        snap.loadedTape          = d.hasLoadedTape();
        snap.playbackActive      = d.isPlaybackActive();
        snap.playbackArmed       = d.isPlaybackArmed();
        snap.rewinding           = d.isRewinding();
        snap.audioAvailable      = d.isAudioAvailable();
        snap.playbackPaused      = d.isPlaybackPaused();
        snap.audioStreamMode     = d.isAudioStreamMode();
        snap.playbackPositionSec = d.getPlaybackPositionSeconds();
        snap.playbackTotalSec    = d.getPlaybackTotalSeconds();
        snap.loadedTransitions   = d.getLoadedTransitionCount();
        snap.recordedTransitions = d.getRecordedTransitionCount();
        snap.volume              = d.getVolume();
        snap.muted               = d.isMuted();
        snap.loadedTapePath      = d.getLoadedTapePath();
        snap.loadInfo            = d.getLoadInfo();
    }

    ImGui::SetNextWindowSize(ImVec2(440, 720), ImGuiCond_FirstUseEver);
    auto result = cassetteDeck->render("Cassette Deck",
                                      show(pom2::PanelId::Cassette),
                                      controller.get(),
                                      snap,
                                      deltaSeconds);

    if (!result.statusMessage.empty()) {
        tapeStatusMessage = std::move(result.statusMessage);
        tapeStatusUntil   = lastFrameTime + 4.0;  // show for 4 seconds
    }
}

void MainWindow::renderHgrPaintWindow()
{
    if (!show(pom2::PanelId::HgrPaint)) return;

    // 64 KB main-RAM (+ IIe aux) snapshot under stateMutex — the editor's
    // per-frame canvas/shadow read source (same idiom as the deck snapshot).
    {
        auto st = controller->lockState();
        const Memory& mem = st.memory();
        hgrPaintMem_.assign(mem.data(), mem.data() + 0x10000);
        if (mem.isIIE())
            hgrPaintAux_.assign(mem.videoAuxData(), mem.videoAuxData() + 0x10000);
        else
            hgrPaintAux_.clear();
    }

    const float w = hgrpaint::kHiresWidth  * 3.0f + 40.0f;
    const float h = hgrpaint::kHiresHeight * 3.0f + 180.0f;
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_FirstUseEver);
    if (hgrPaintEditor->takeFocusRequest()) {
        ImGui::SetNextWindowFocus();
        ImGui::SetNextWindowCollapsed(false);
    }
    if (ImGui::Begin("Paint Editor###HGR Paint Editor", &show(pom2::PanelId::HgrPaint)))
        hgrPaintEditor->render(hgrPaintMem_, hgrPaintAux_.empty() ? nullptr
                                                                  : &hgrPaintAux_);
    ImGui::End();
    hgrpaint::PaintClip selection;
    bool secondPage = false;
    if (hgrPaintEditor->takeSpriteSelection(selection, secondPage)) {
        hgrSpriteEditor->editSelection(selection, secondPage);
        show(pom2::PanelId::HgrSprite) = true;
    }
}

// A font dropped on POM2's window (onFileDrop, MainWindow_Input.cpp). A
// .ttf/.ttc/.otf/.bdf is a font wherever it lands: the Paint editor opens on
// its Text tool with it (it used to be refused as "neither a disk image nor
// a known ROM dump"). A picture is a sheet of characters only when dropped
// ON the Paint editor showing its Text tool; anywhere else it falls through
// to the routes it always took. Runs inside glfwPollEvents, between two
// frames: the editor is told, not drawn (offerFontFile calls no ImGui).
bool MainWindow::routePaintFontDrop(int count, const char** paths, bool atPointer)
{
    if (!hgrPaintEditor) return false;
    const auto offer = [&](const char* path) {
        show(pom2::PanelId::HgrPaint) = true;
        const std::string name = pom2::utf8(pom2::fsPath(path).filename());
        tapeStatusMessage = hgrPaintEditor->offerFontFile(path)
            ? "Paint editor font: " + name
            : "Font not loaded: " + name + " (the Paint editor says why)";
        tapeStatusUntil = lastFrameTime + 4.0;
    };
    for (int i = 0; i < count; ++i)
        if (paths[i] && hgrpaint::isFontFileName(paths[i])) { offer(paths[i]); return true; }
    double x = 0, y = 0;
    if (atPointer && window) glfwGetCursorPos(window, &x, &y);
    if (!hgrPaintEditor->takesFontPictureDrop(atPointer && window, static_cast<float>(x),
                                              static_cast<float>(y)))
        return false;
    for (int i = 0; i < count; ++i)
        if (paths[i] && hgrpaint::isFontPictureName(paths[i])) { offer(paths[i]); return true; }
    return false;
}

void MainWindow::renderHgrSpriteWindow()
{
    if (!show(pom2::PanelId::HgrSprite)) return;
    {
        auto st = controller->lockState();
        const Memory& mem = st.memory();
        hgrPaintMem_.assign(mem.data(), mem.data() + 0x10000);
        if (mem.isIIE())
            hgrPaintAux_.assign(mem.videoAuxData(), mem.videoAuxData() + 0x10000);
        else
            hgrPaintAux_.clear();
    }
    ImGui::SetNextWindowSize(ImVec2(760, 560), ImGuiCond_FirstUseEver);
    if (hgrSpriteEditor->takeFocusRequest()) {
        ImGui::SetNextWindowFocus();
        ImGui::SetNextWindowCollapsed(false);
    }
    if (ImGui::Begin("HGR Sprite Editor", &show(pom2::PanelId::HgrSprite)))
        hgrSpriteEditor->render(hgrPaintMem_, hgrPaintAux_.empty() ? nullptr
                                                                   : &hgrPaintAux_);
    ImGui::End();
    hgrpaint::PaintClip sprite;
    bool secondPage = false;
    if (hgrSpriteEditor->takePaintStamp(sprite, secondPage)) {
        hgrPaintEditor->pasteSprite(std::move(sprite), secondPage);
        show(pom2::PanelId::HgrPaint) = true;
    }
}

void MainWindow::driveRewindHold(bool held)
{
    // Edge-detect: hold → step the machine backwards one frame; release →
    // resume live from the rewound point. No-op when recording is off
    // (holdRewind/beginScrub bail out), so it never surprises a non-user.
    if (held)                  rewindPanel_->holdRewind(*controller, 1);
    else if (rewindHeldPrev_)  rewindPanel_->releaseHold(*controller);
    rewindHeldPrev_ = held;
}

void MainWindow::toggleMachinePause()
{
    // Releasing F6 completes the rewind gesture before a manual pause or
    // resume can take effect.
    if (rewindHeldPrev_) return;
    using Mode = EmulationController::Mode;
    const bool pausing = controller->getMode() == Mode::Running;
    controller->setMode(pausing ? Mode::Stopped : Mode::Running);
    // An open Debugger comes forward on the PC (a closed one stays closed).
    if (pausing) debuggerPanel->focusOnUserPause();
}

void MainWindow::renderRewindWindow(float deltaSeconds)
{
    if (!show(pom2::PanelId::Rewind)) return;
    auto result = rewindPanel_->render("Rewind", show(pom2::PanelId::Rewind), *controller, deltaSeconds);
    // The one rewind setting a user actually tunes had no key at all: the
    // ring came back at its 30 s default every launch. Persisted in SECONDS
    // (not frames) because the frame budget depends on the profile's refresh
    // rate, and the profile can change between sessions.
    if (result.historySecondsChanged > 0) {
        settings->setInt("rewind_history_seconds",
                         result.historySecondsChanged);
        settings->save();
    }
    if (!result.statusMessage.empty()) {
        tapeStatusMessage = std::move(result.statusMessage);
        tapeStatusUntil   = lastFrameTime + 3.0;
    }
}
void MainWindow::renderAbstractionPanel()
{
    if (!show(pom2::PanelId::Abstraction)) return;
    if (!abstractionPanel)
        abstractionPanel = std::make_unique<pom2::AbstractionLevels_ImGui>();

    using Panel = pom2::AbstractionLevels_ImGui;
    using Live  = Panel::Live;
    Panel::Snapshot snap;

    // Plug state comes from the slot plan rather than from the dozen
    // `*Card` pointers (one uniform test that covers every catalogued card,
    // including the ones MainWindow keeps no pointer to) AND from the live
    // bus — the plan alone showed a refused ROM-gated card as Active
    // (`pom2::slotPlanKeyLive`, pinned by abstraction_catalog).
    static_assert(SlotBus::kSlotCount == 8, "slotPlanKeyLive takes 8 slots");
    std::array<bool, SlotBus::kSlotCount> occupied{};
    // Card flags read under the lock with the topology: `useBitLss` is
    // rewritten under stateMutex by an AI-thread WOZ insert and by a
    // snapshot restore, which these rows used to race every frame (bug hunt
    // 2026-11-17). The pointers themselves are UI-thread-confined.
    bool diskIIBitLss = false, smartPortLironRom = false;
    {
        auto st = controller->lockState();
        for (int s = 1; s < SlotBus::kSlotCount; ++s)
            occupied[static_cast<std::size_t>(s)] = st.memory().slotBus().isPlugged(s);
        if (auto* d = primaryDiskII())        diskIIBitLss      = d->usingBitLss();
        if (auto* sp = primarySmartPortCard()) smartPortLironRom = sp->isLironRomLoaded();
    }
    auto plugged = [&](const char* key) {
        return pom2::slotPlanKeyLive(slotCards, occupied, key);
    };
    auto row = [&](const char* id, Live live, const char* detail = "") {
        Panel::Row r;
        r.id     = id;
        r.live   = live;
        r.detail = detail;
        snap.rows.push_back(std::move(r));
    };
    // A card that is plugged but running its fallback ROM: still working,
    // still wrong about its level. `actual` is where it really sits.
    auto degradable = [&](const char* id, bool isPlugged, bool atFullLevel,
                          pom2::AbsLevel fallback, const char* why) {
        Panel::Row r;
        r.id = id;
        if      (!isPlugged)   r.live = Live::NotPlugged;
        else if (atFullLevel)  r.live = Live::Active;
        else                 { r.live = Live::Degraded; r.actual = fallback;
                               r.detail = why; }
        snap.rows.push_back(std::move(r));
    };

    // ── Storage ─────────────────────────────────────────────────────────
    // Disk II is the sharpest case in the whole table: no P6 dump and no WOZ
    // mounted means the legacy 32-cycle nibble gate, which reads stock DOS
    // 3.3 fine and loses every bitstream-reading protection. `usingBitLss()`
    // is the honest test — a mounted WOZ forces the bit-level path (POM2's
    // own sequencer when there is no roms/diskii_p6.rom).
    degradable("diskii", primaryDiskII() != nullptr,
               diskIIBitLss, pom2::AbsLevel::H1,
               "roms/diskii_p6.rom absent and no WOZ mounted — running the "
               "legacy 32-cycle nibble gate, which cannot decode "
               "bitstream-level copy protection.");
    row("diskimage", primaryDiskII() ? Live::Active : Live::NotPlugged);
    row("cffa", plugged("cffa")        ? Live::Active : Live::NotPlugged);
    row("cffa3", plugged("cffa3")      ? Live::Active : Live::NotPlugged);
    row("hdv",  plugged("hdv")         ? Live::Active : Live::NotPlugged);
    row("superdrive", plugged("superdrive") ? Live::Active : Live::NotPlugged);
    row("liron", plugged("liron") ? Live::Active : Live::NotPlugged);
    degradable("smartportcard", plugged("smartport35"),
               smartPortLironRom,
               pom2::AbsLevel::H1,
               "roms/liron.rom absent — the slot page and the $C800 bank are "
               "POM2's synthetic firmware instead of the real Liron ROM.");
    {
        const bool iicClass =
            activeProfile == pom2::SystemProfile::AppleIIc ||
            activeProfile == pom2::SystemProfile::AppleIIcPlus ||
            activeProfile == pom2::SystemProfile::AppleIIcPAL;
        row("iicsp", iicClass ? Live::Active : Live::NotPlugged,
            iicClass ? "Armed only by an explicit boot from slot 5; every "
                       "reset disarms it." : "");
        row("iwm", activeProfile == pom2::SystemProfile::AppleIIcPlus
                       ? Live::Active : Live::NotPlugged);
        row("sony35", (iicClass || plugged("smartport35") || plugged("superdrive"))
                       ? Live::Active : Live::NotPlugged);
    }
    row("prodosvol", Live::NotApplicable);

    // ── Input, clocks, printing ─────────────────────────────────────────
    const auto mouseInventory = mouseCoordinator_->capture();
    row("iicmouse", mouseInventory.iicPlugged ? Live::Active : Live::NotApplicable);
    row("mouse",   mouseInventory.mamePlugged     ? Live::Active : Live::NotPlugged);
    row("mouseaw", mouseInventory.appleWinPlugged ? Live::Active : Live::NotPlugged);
    degradable("clock", plugged("clock"),
               devicePanelCoordinator_->captureInventory().clockRomFromDump,
               pom2::AbsLevel::H1,
               "roms/thunderclock_u9_v1.3.bin absent — running the synthetic "
               "ProDOS-signature stub, so tools that pull the driver off the "
               "card find nothing.");
    degradable("grappler", plugged("grappler"),
               printerCoordinator_->captureHost(*controller).grapplerRomLoaded,
               pom2::AbsLevel::H1,
               "roms/grappler_plus.bin absent — running buildStubRom(), so "
               "the real Orange Micro firmware is not executing.");
    row("printercard", plugged("printer") ? Live::Active : Live::NotPlugged);
    row("nsclock", controller->noSlotClock().isEnabled()
                       ? Live::Active : Live::NotPlugged);

    // ── Video ───────────────────────────────────────────────────────────
    // Exactly one of the two colour paths is running, which makes this pair
    // the clearest live illustration of the axis in the whole panel.
    {
        const auto hi = display->getHiResMode();
        const bool oe = (hi == Apple2Display::HiResMode::ColorCompositeOE ||
                         hi == Apple2Display::HiResMode::ColorCompositeOECpu);
        const bool colour = hi != Apple2Display::HiResMode::MonoWhite &&
                            hi != Apple2Display::HiResMode::MonoGreen &&
                            hi != Apple2Display::HiResMode::MonoAmber &&
                            hi != Apple2Display::HiResMode::ChatMauveRGB;
        row("oe",  oe ? Live::Active : Live::NotPlugged,
            oe ? "Signal-level demodulation of the 14.318 MHz 1-bit stream."
               : "Pick a Composite (OpenEmulator) mode in Display to run it.");
        row("lut", colour && !oe ? Live::Active : Live::NotPlugged,
            colour && !oe ? "Artifact colours are read from a table; no signal "
                            "is synthesised." : "Colour LUT bypassed.");
    }
    row("chatmauve", devicePanelCoordinator_->captureInventory().chatMauvePlugged()
                         ? Live::Active : Live::NotPlugged);

    // ── Audio, network, CPU ─────────────────────────────────────────────
    row("mockingboard", (plugged("mockingboard_i") || plugged("mockingboard") || plugged("mockingboard_c") ||
                         plugged("megaaudio") ||
                         plugged("phasor")) ? Live::Active : Live::NotPlugged);
    row("ssi263", (plugged("echoplus") || plugged("mockingboard_c"))
                      ? Live::Active : Live::NotPlugged);
    row("tms5220", plugged("echoplus_tms") ? Live::Active : Live::NotPlugged);
    // Same shape as the Grappler+ and the Liron: plugged with Apple's EPROM
    // is L2, plugged on the hand-assembled fallback page is H1 and says so.
    // Not on a //c: its two ports are not slots, the machine's own ROM
    // serves $C100/$C200, and the card there models the soldered ACIAs
    // only — nothing is degraded by the EPROM's absence.
    degradable("ssc", primarySerialCard() != nullptr,
               primarySerialCard() &&
                   (primarySerialCard()->firmwareLoaded() ||
                    pom2::profileConfig(activeProfile).noPhysicalSlots),
               pom2::AbsLevel::H1,
               "roms/ssc_341-0065-a.bin absent — running the hand-assembled "
               "slot page (PR#n / IN#n hooks + Pascal ID), not Apple's "
               "firmware; programs that probe the EPROM see the stub.");
    row("uthernet",  plugged("uthernet")  ? Live::Active : Live::NotPlugged);
    row("uthernet2", plugged("uthernet2") ? Live::Active : Live::NotPlugged);
    // The one entry in this group that used to report nothing, so it
    // defaulted to NotApplicable ("always present") — which is exactly the
    // silent-degradation blind spot the panel exists to close. libslirp is
    // an OPTIONAL build dependency: without it the cards get POM2's built-in
    // NAT (NetworkCardSettings.cpp), so the row is live either way.
#ifdef POM2_HAVE_SLIRP
    row("netbackend", Live::Active,
        "libslirp linked — user-mode NAT available to both Uthernet cards.");
#else
    row("netbackend", Live::Active,
        "Built without libslirp — POM2's built-in NAT carries both Uthernet "
        "cards.");
#endif
    row("fujinet",   plugged("fujinet")   ? Live::Active : Live::NotPlugged);
    row("softcard",  plugged("softcard")  ? Live::Active : Live::NotPlugged);
    row("alscpm",    plugged("alscpm")    ? Live::Active : Live::NotPlugged);
    row("softcard2", plugged("softcard2") ? Live::Active : Live::NotPlugged);
    row("applicard", plugged("applicard") ? Live::Active : Live::NotPlugged);
    row("saturn",    plugged("saturn")    ? Live::Active : Live::NotPlugged);
    // Plugged or not, nothing else: the ROM-gated ones among these
    // (slinky, videoterm, grappler1, pic, workstation) refuse the slot when
    // their dump is missing — `plugged` sees the empty slot — so a plugged
    // one is always at its level.
    for (const char* id : {"slinky", "transwarp", "videoterm", "vidhd", "porteparole",
                           "workstation", "grappler1", "pic", "4play", "snesmax",
                           "passportmidi", "alf", "scsi-revc"})
        row(id, plugged(id) ? Live::Active : Live::NotPlugged);
    row("sam", (plugged("sam") || plugged("megaaudio_sam")) ? Live::Active : Live::NotPlugged);
    // The socket accelerators sit under the CPU, not in a slot.
    row("zipchip",  controller->zipChipInstalled()  ? Live::Active : Live::NotPlugged);
    row("fastchip", controller->fastChipInstalled() ? Live::Active : Live::NotPlugged);
    {
        // Which firmware the plugged 7710 runs, read off the card itself.
        int ccsSlot = 0;
        bool ccsProm = false;
        {
            auto st = controller->lockState();
            for (int sl = 1; sl < SlotBus::kSlotCount && !ccsSlot; ++sl)
                if (auto* c = dynamic_cast<Ccs7710Card*>(st.memory().slotBus().peripheral(sl))) {
                    ccsSlot = sl;
                    ccsProm = c->promsLoaded();
                }
        }
        row("ccs7710",      ccsSlot && ccsProm  ? Live::Active : Live::NotPlugged);
        row("ezcolor",      plugged("ezcolor") ? Live::Active : Live::NotPlugged);
        row("ccs7710_pom2", ccsSlot && !ccsProm ? Live::Active : Live::NotPlugged);
        Panel::ToggleState t;
        t.id           = pom2::AbsToggle::SerialFirmware;
        t.title        = "CCS 7710 firmware";
        t.needsRestart = true;
        t.low.label    = "CCS's 7710-03 PROMs execute";
        t.low.level    = pom2::AbsLevel::L2;
        t.low.available = !pom2::findResource(Ccs7710Card::kPromHiPath).empty() &&
                          !pom2::findResource(Ccs7710Card::kPromLoPath).empty();
        t.low.blockedBy = "roms/ccs7710_03h.u5 and roms/ccs7710_03l.u6 are needed";
        t.low.why      = "The real page: the reference.";
        t.high.label   = "POM2's firmware page";
        t.high.level   = pom2::AbsLevel::H1;
        t.high.why     = "Written to the 7710-03's behaviour, terminal mode and\n"
                         "commands included, and compared with it (ccs7710_card):\n"
                         "same bytes, screens and 6850 control at every step.\n"
                         "Its loop timing is its own (RNDL steps differently).";
        t.selected     = ccsSlot ? (ccsProm ? 0 : 1) : -1;
        if (t.selected < 0)
            t.note = "No CCS 7710 is plugged — add one in Slot Configuration.";
        snap.toggles.push_back(std::move(t));
    }
    {
        int danSlot = 0;
        bool danEprom = false;
        {
            auto st = controller->lockState();
            for (int sl = 1; sl < SlotBus::kSlotCount && !danSlot; ++sl)
                if (auto* c = dynamic_cast<Dan2Card*>(st.memory().slotBus().peripheral(sl))) {
                    danSlot = sl;
                    danEprom = c->epromLoaded();
                }
        }
        row("dan2",      danSlot && danEprom  ? Live::Active : Live::NotPlugged);
        row("dan2_pom2", danSlot && !danEprom ? Live::Active : Live::NotPlugged);
        Panel::ToggleState t;
        t.id           = pom2::AbsToggle::Dan2Firmware;
        t.title        = "DAN ][ firmware";
        t.needsRestart = true;
        t.low.label    = "The card's EPROM executes";
        t.low.level    = pom2::AbsLevel::L2;
        t.low.available = !pom2::findResource(Dan2Card::kEpromPath).empty();
        t.low.blockedBy = "roms/dan2_eprom.bin is needed";
        t.low.why      = "The real page: the reference.";
        t.high.label   = "POM2's firmware page";
        t.high.level   = pom2::AbsLevel::H1;
        t.high.why     = "Boot + ProDOS driver over the same protocol, compared\n"
                         "with the EPROM call by call (dan2_card). No boot menu.";
        t.selected     = danSlot ? (danEprom ? 0 : 1) : -1;
        if (t.selected < 0)
            t.note = "No DAN ][ is plugged — add one in Slot Configuration.";
        snap.toggles.push_back(std::move(t));
    }
    row("ultraterm", plugged("ultraterm") ? Live::Active : Live::NotPlugged);
    row("premium_softcard", plugged("premium_softcard") ? Live::Active : Live::NotPlugged);
    row("z80",       (plugged("softcard") || plugged("alscpm") || plugged("softcard2")
                      || plugged("applicard") || plugged("premium_softcard"))
                         ? Live::Active : Live::NotPlugged);

    // ── The switchable boundaries ───────────────────────────────────────
    // Availability is gated on the dump each low side needs, because the
    // whole point of the panel is that a missing dump silently costs you a
    // level — offering a switch that would land on the fallback would repeat
    // the exact mistake it exists to expose.
    auto have = [](const char* rel) {
        return !pom2::findResource(rel).empty();
    };
    if (!mouseInventory.iicPlugged) {
        Panel::ToggleState t;
        t.id           = pom2::AbsToggle::MouseCard;
        t.title        = "Mouse Card";
        t.needsRestart = true;
        t.low.label    = "MAME — the M68705 MCU executes its mask ROM";
        t.low.level    = pom2::AbsLevel::L0;
        t.low.available = have("roms/mouse_341-0270-c.bin") &&
                          have("roms/mouse_341-0269.bin");
        t.low.blockedBy = "both roms/mouse_341-0270-c.bin (slot EPROM) and "
                          "roms/mouse_341-0269.bin (MCU mask ROM) are needed";
        t.low.why      = "Decodes real quadrature edges: at most one edge per\n"
                         "axis per MCU PortB read, so fast host motion is\n"
                         "rate-limited exactly as the hardware limits it.";
        t.high.label   = "AppleWin HLE — the MCU is a C++ state machine";
        t.high.level   = pom2::AbsLevel::H1;
        t.high.available = have("roms/mouse_341-0270-c.bin");
        t.high.blockedBy = "roms/mouse_341-0270-c.bin (slot EPROM) is needed";
        t.high.why     = "Copies the host delta straight into the HLE'd MCU,\n"
                         "so it never drops motion — smoother, and less\n"
                         "correct. Needs a compensating absolute cursor sync\n"
                         "the L0 card does not.";
        const auto mousePlugged = mouseCoordinator_->capture();
        t.selected     = mousePlugged.mamePlugged ? 0
                       : (mousePlugged.appleWinPlugged ? 1 : -1);
        if (t.selected < 0)
            t.note = "Neither is plugged — add a mouse in Slot Configuration "
                     "first, then switch levels here.";
        snap.toggles.push_back(std::move(t));
    }
    {
        Panel::ToggleState t;
        t.id           = pom2::AbsToggle::BlockStorage;
        t.title        = "ProDOS block storage";
        t.needsRestart = true;
        t.low.label    = "CFFA 2.0 — the real 4 KB firmware executes over ATA";
        t.low.level    = pom2::AbsLevel::L2;
        t.low.available = have("roms/cffa20ee02.bin") ||
                          have("roms/cffa20eec02.bin");
        t.low.blockedBy = "roms/cffa20ee02.bin (or the 65C02 variant) is needed";
        t.low.why      = "An ATA taskfile model isomorphic to MAME's\n"
                         "cs0_r/cs0_w, driven by the card's own firmware.\n"
                         "Skips DMA / IRQ / SMART.";
        t.high.label   = "HDV card — synthetic ROM, 4-register port, memcpy";
        t.high.level   = pom2::AbsLevel::H1;
        t.high.why     = "H1 IS the feature here: it mounts .hdv/.2mg\n"
                         "directly with no card ROM dump at all. The ProDOS\n"
                         "block corpus has no protection to lose.";
        t.selected     = plugged("cffa") ? 0 : (plugged("hdv") ? 1 : -1);
        if (t.selected < 0)
            t.note = "Neither is plugged — add one in Slot Configuration "
                     "first, then switch levels here.";
        snap.toggles.push_back(std::move(t));
    }
    {
        Panel::ToggleState t;
        t.id           = pom2::AbsToggle::PrinterIface;
        t.title        = "Printer interface";
        t.needsRestart = true;
        t.low.label    = "Grappler+ — the real Orange Micro EPROM executes";
        t.low.level    = pom2::AbsLevel::L2;
        t.low.available = have("roms/grappler_plus.bin");
        t.low.blockedBy = "roms/grappler_plus.bin is needed";
        t.low.why      = "Status byte, register decode, $C800 banking and the\n"
                         "S1 DIPs, line-cited against MAME grappler.cpp.\n"
                         "What AppleWorks and the graphics dumps expect.";
        t.high.label   = "Printer card — synthetic ROM, PR#n hook only";
        t.high.level   = pom2::AbsLevel::H1;
        t.high.why     = "A CSWL/CSWH hook, a 4-byte trampoline and a real\n"
                         "Pascal 1.1 entry block. No PROM dump exists to run:\n"
                         "there is no one card this models.";
        t.selected     = plugged("grappler") ? 0 : (plugged("printer") ? 1 : -1);
        if (t.selected < 0)
            t.note = "Neither is plugged — add one in Slot Configuration "
                     "first, then switch levels here.";
        snap.toggles.push_back(std::move(t));
    }
    {
        Panel::ToggleState t;
        t.id         = pom2::AbsToggle::CompositeVideo;
        t.title      = "Colour pipeline";
        t.low.label  = "Composite (OpenEmulator) — demodulate a real signal";
        t.low.level  = pom2::AbsLevel::L1;
        t.low.why    = "The display emits a 14.318 MHz 1-bit luminance\n"
                       "stream; the shader demodulates Y/I/Q off the\n"
                       "subcarrier. Artifact colour is EMERGENT.";
        t.high.label = "Artifact LUT — look the colour up per dot pattern";
        t.high.level = pom2::AbsLevel::H1;
        t.high.why   = "MAME's composite colour tables: the RESULT of NTSC\n"
                       "artifacting, tabulated. Cheap, sharp, and unable to\n"
                       "show anything the table has no entry for.";
        const auto hi = display->getHiResMode();
        t.selected   = (hi == Apple2Display::HiResMode::ColorCompositeOE ||
                        hi == Apple2Display::HiResMode::ColorCompositeOECpu) ? 0
                     : (hi == Apple2Display::HiResMode::MonoWhite ||
                        hi == Apple2Display::HiResMode::MonoGreen ||
                        hi == Apple2Display::HiResMode::MonoAmber ||
                        hi == Apple2Display::HiResMode::ChatMauveRGB) ? -1 : 1;
        t.note       = "Mono and RGB modes bypass both composite colour paths.";
        snap.toggles.push_back(std::move(t));
    }

    const Panel::Request req = abstractionPanel->render(&show(pom2::PanelId::Abstraction),
                                                       snap);
    switch (req.toggle) {
        case pom2::AbsToggle::None:
            break;
        case pom2::AbsToggle::MouseCard:
            swapSlotCardVariant(req.option == 0 ? "mouseaw" : "mouse",
                                req.option == 0 ? "mouse" : "mouseaw");
            break;
        case pom2::AbsToggle::BlockStorage:
            swapSlotCardVariant(req.option == 0 ? "hdv" : "cffa",
                                req.option == 0 ? "cffa" : "hdv");
            break;
        case pom2::AbsToggle::PrinterIface:
            swapSlotCardVariant(req.option == 0 ? "printer" : "grappler",
                                req.option == 0 ? "grappler" : "printer");
            break;
        // Both through applySettingWithRebuild, like the three toggles above
        // go through swapSlotCardVariant: these two used to save the key
        // BEFORE the rebuild and never undo it, so a refused rebuild left the
        // next launch running the level the user was told could not be
        // applied. Saved only once the machine took it. The keys stay LITERAL
        // at the call site — tools/check_settings_keys.sh reads the writes
        // statically, and a key behind a variable reads as never written.
        case pom2::AbsToggle::SerialFirmware:
            applyFirmwareToggle("ccs7710_firmware",
                                req.option == 0 ? "ccs" : "pom2");
            break;
        case pom2::AbsToggle::Dan2Firmware:
            applyFirmwareToggle("dan2_firmware",
                                req.option == 0 ? "eprom" : "pom2");
            break;
        case pom2::AbsToggle::CompositeVideo:
            // No restart: the colour pipeline is a render-path choice, and
            // the machine never sees it. Persisted by the dtor's hi_res_mode
            // write, exactly like a View-menu pick.
            display->setHiResModeSynced(
                req.option == 0 ? Apple2Display::HiResMode::ColorCompositeOE
                                : Apple2Display::HiResMode::ColorNTSC);
            lastColorHiResMode_ = display->getHiResMode();
            break;
    }
}

void MainWindow::ensureKeyboardImageLoaded()
{
    const auto& skin = pom2::keyboardSkin(activeProfile);
    if (kbImageResource_ != skin.image) {
        if (kbImageTex_) {
            const GLuint tex = kbImageTex_;
            glDeleteTextures(1, &tex);
        }
        kbImageTex_ = 0;
        kbImageW_ = kbImageH_ = 0;
        kbImageTried_ = false;
        kbImageError_.clear();
        kbImageResource_ = skin.image;
        if (keyboardPanel) keyboardPanel->releaseAll();
    }
    if (kbImageTried_) return;
    kbImageTried_ = true;

    const std::string path = pom2::findResource(skin.image);
    if (path.empty()) {
        kbImageError_ = "not found in any resource search dir";
        return;
    }
    int w = 0, h = 0, channels = 0;
    unsigned char* pixels = stbi_load(path.c_str(), &w, &h, &channels, 4);
    if (!pixels) {
        kbImageError_ = stbi_failure_reason() ? stbi_failure_reason()
                                              : "decode failed";
        return;
    }
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    // LINEAR both ways: the photo is 2578 px wide and the window is usually
    // narrower, so it is nearly always minified — GL_NEAREST turned the key
    // legends into aliased mush at every size but 1:1.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    stbi_image_free(pixels);

    kbImageTex_ = tex;
    kbImageW_   = w;
    kbImageH_   = h;
}

void MainWindow::renderKeyboardPanel()
{
    if (!show(pom2::PanelId::Keyboard)) {
        // A latched Open-Apple must not outlive the window that shows it as
        // down: with the panel closed there is nothing to un-latch it with,
        // and the guest would see a key held forever.
        //
        // EDGE-TRIGGERED on the close, not run every frame the window is
        // shut. `keyboardPanel` is never destroyed once built, so the
        // unconditional form kept firing for the rest of the session — and
        // since it wrote $C061/$C062 directly, it also stamped the host's
        // Left/Right Alt back to false 60x/s. Dropping only THIS source and
        // letting `pushAppleKeys()` re-OR is what keeps Alt working.
        if (keyboardPanel && kbPanelWasOpen_) {
            keyboardPanel->releaseAll();
            appleKeys_.releasePanel();
            pushAppleKeys();
        }
        kbPanelWasOpen_ = false;
        return;
    }
    kbPanelWasOpen_ = true;
    ensureKeyboardImageLoaded();
    if (!keyboardPanel)
        keyboardPanel = std::make_unique<pom2::Keyboard_ImGui>();

    const auto ev = keyboardPanel->render(&show(pom2::PanelId::Keyboard), kbImageTex_,
                                          kbImageW_, kbImageH_, kbImageError_,
                                          pom2::keyboardSkin(activeProfile));

    // The Apple keys are LEVELS, not events: $C061/$C062 bit 7 reads the
    // switch, so the latch has to be pushed every frame for as long as it is
    // down, exactly like the host's Left/Right Alt in onKey.
    const auto& lat = keyboardPanel->latches();
    appleKeys_.setPanel(lat.openApple, lat.solidApple);
    pushAppleKeys();

    if (!ev.key) return;

    const pom2::KeyHotspot& k = *ev.key;
    bool consumedOneShots = false;

    if (k.kind == pom2::KeyKind::Char) {
        char c = ev.latches.shift ? k.shift : k.base;
        // Caps Lock is a LETTER latch on the //e, not a shift: it uppercases
        // A-Z and leaves the digit row alone (which is why the number keys
        // still need Shift for their symbols on a real machine).
        if (ev.latches.caps && c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
        uint8_t code = static_cast<uint8_t>(c);
        if (ev.latches.control) {
            // Ctrl-A..Ctrl-Z = $01..$1A, on either case of the letter.
            const char up = (c >= 'a' && c <= 'z')
                                ? static_cast<char>(c - 'a' + 'A') : c;
            if (up >= 'A' && up <= 'Z') {
                code = static_cast<uint8_t>(up - 'A' + 1);
            } else {
                // ...and Ctrl+punctuation through the SAME table the host
                // path uses (Apple IIe Technical Reference Table 2-3): `2 @`
                // -> $00, `6 ^` -> $1E, `- _` -> $1F, `[` -> $1B, `\` ->
                // $1C, `]` -> $1D. Only A-Z was mapped here, so the panel
                // sent the plain character for those six caps — and $00,
                // $1E and $1F were unreachable from it at all. That matters:
                // the panel IS the documented route when
                // `keyboard_alt_apple_keys` is off or the host layout cannot
                // form the chord, i.e. exactly for the users with no other
                // way to type them.
                const char one[2] = { c, '\0' };
                const int punct = pom2::keychord::ctrlPunctCode(one, 0);
                if (punct >= 0) code = static_cast<uint8_t>(punct);
            }
        }
        injectAscii(code);
        consumedOneShots = true;
    } else {
        switch (k.action) {
            case pom2::KeyAction::Esc:    injectAscii(0x1B); break;
            case pom2::KeyAction::Tab:    injectAscii(0x09); break;
            case pom2::KeyAction::Return: injectAscii(0x0D); break;
            // $7F is what the //e's DELETE cap actually generates. It is NOT
            // the $08 the host Backspace injects — that one is the left
            // arrow's code, which is what a II/II+ had instead of a DELETE
            // key. The cap in the photo says Del, so it sends Del.
            // A ][ / ][+ has no DELETE key: nothing, as the host Delete.
            case pom2::KeyAction::Delete:
                if (pom2::profileConfig(activeProfile).iieMode) injectAscii(0x7F);
                break;
            case pom2::KeyAction::Left:   injectAscii(0x08); break;
            case pom2::KeyAction::Right:  injectAscii(0x15); break;
            case pom2::KeyAction::Down:   injectAscii(0x0A); break;
            case pom2::KeyAction::Up:     injectAscii(0x0B); break;
            case pom2::KeyAction::Reset:
                // Faithful: RESET alone does nothing on any Apple II — the
                // key is wired through the keyboard encoder's Ctrl line
                // precisely so a stray knock cannot reboot the machine. So
                // the panel refuses too, and says why, rather than quietly
                // being more dangerous than the hardware.
                if (!ev.latches.control) {
                    tapeStatusMessage =
                        "Reset needs Control — latch CONTROL, then click Reset "
                        "(Open-Apple too for a cold boot).";
                    tapeStatusUntil = lastFrameTime + 6.0;
                    break;
                }
                // Open-Apple+Ctrl+Reset is the //e's cold boot; Ctrl+Reset
                // alone is the warm one. Same two verbs as F12 / F11.
                if (ev.latches.openApple) {
                    controller->hardReset();
                    tapeStatusMessage = "Open-Apple + Ctrl + Reset — cold boot";
                } else {
                    controller->softReset();
                    tapeStatusMessage = "Ctrl + Reset";
                }
                tapeStatusUntil  = lastFrameTime + 3.0;
                consumedOneShots = true;
                break;
            default: break;
        }
        if (k.action != pom2::KeyAction::Reset) consumedOneShots = true;
    }

    if (consumedOneShots) keyboardPanel->clearOneShots();
}

void MainWindow::ensureAboutImageLoaded()
{
    if (aboutImageTried_) return;
    aboutImageTried_ = true;

    const std::string path = pom2::findResource("pic/Apple_II_plus.jpg");
    if (path.empty()) return;

    int w = 0, h = 0, channels = 0;
    unsigned char* pixels = stbi_load(path.c_str(), &w, &h, &channels, 4);
    if (!pixels) return;

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    stbi_image_free(pixels);

    aboutImageTex_ = tex;
    aboutImageW_   = w;
    aboutImageH_   = h;
}

void MainWindow::renderWelcomePanelWindow()
{
    if (!show(pom2::PanelId::Welcome)) return;
    ImGui::SetNextWindowSize(ImVec2(620, 0), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Welcome to POM2###welcomePanel", &show(pom2::PanelId::Welcome),
                      ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }

    // ── "Welcome", in the six colours of the Apple logo ──────────────
    // One colour per letter, top stripe to bottom stripe: green, yellow,
    // orange, red, purple, blue. Drawn with the draw list at three times
    // the text size, then the cursor is moved under it.
    {
        static const ImU32 kRainbow[6] = {
            IM_COL32( 97, 187,  70, 255),   // green
            IM_COL32(253, 184,  39, 255),   // yellow
            IM_COL32(245, 130,  31, 255),   // orange
            IM_COL32(224,  58,  62, 255),   // red
            IM_COL32(150,  61, 151, 255),   // purple
            IM_COL32(  0, 157, 220, 255),   // blue
        };
        const char* const word = "Welcome";
        ImFont* font = ImGui::GetFont();
        const float size = ImGui::GetFontSize() * 3.0f;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        ImVec2 at = ImGui::GetCursorScreenPos();
        const float left = at.x;
        for (int i = 0; word[i]; ++i) {
            const char letter[2] = {word[i], 0};
            draw->AddText(font, size, at, kRainbow[i % 6], letter);
            at.x += font->CalcTextSizeA(size, 1000.0f, 0.0f, letter).x;
        }
        // "to POM2", in the theme's text colour, on the same baseline.
        at.x += size * 0.25f;
        draw->AddText(font, size * 0.55f, ImVec2(at.x, at.y + size * 0.36f),
                      ImGui::GetColorU32(ImGuiCol_Text), "to POM2 " POM2_VERSION_STRING);
        ImGui::Dummy(ImVec2(at.x - left + size * 4.5f, size * 1.15f));
    }

    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 580.0f);

    // ── No-ROM banner ────────────────────────────────────────────────
    // The single biggest newcomer trip-up: ROMs are user-provided and the
    // machine shows a bare "NO ROM" screen without them. Surface the fix
    // first, in red, only while no ROM is loaded.
    if (!romLoaded_) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.45f, 1.0f));
        ImGui::TextWrapped("No Apple II ROM is loaded yet.");
        ImGui::PopStyleColor();
        ImGui::TextWrapped(
            "POM2 packages carry no Apple firmware (it is copyrighted); the "
            "dumps come from Help \xe2\x96\xb8 ROM Status \xe2\x96\xb8 "
            "Download missing ROMs, or from your own files (drop "
            "them onto this window). Then use Reload ROM below, or relaunch.");
        ImGui::Spacing();

        // Which file the *active* profile wants, and where POM2 looks.
        const auto& cfg = pom2::profileConfig(activeProfile);
        if (!cfg.romProbeOrder.empty()) {
            ImGui::Text("Expected ROM for %.*s:",
                        static_cast<int>(cfg.displayName.size()),
                        cfg.displayName.data());
            for (const auto& cand : cfg.romProbeOrder)
                ImGui::BulletText("%s", cand.c_str());
        }
        ImGui::Spacing();
        ImGui::TextUnformatted("POM2 searches these folders (first hit wins):");
        for (const auto& dir : pom2::resourceSearchDirs()) {
            // The empty entry IS the working directory (resourceSearchDirs):
            // printed as is, it was a blank bullet.
            std::error_code ec;
            const auto cwd = dir.empty() ? std::filesystem::current_path(ec) : dir;
            ImGui::BulletText("%s%s", pom2::utf8(cwd).c_str(),
                              dir.empty() ? "  (the current folder)" : "");
        }

        ImGui::Spacing();
#ifndef __EMSCRIPTEN__
        if (ImGui::Button("Reload ROM (re-probe folders)"))
            reloadMissingFirmware();
        ImGui::SameLine();
#endif
        ImGui::TextDisabled("(%s)", romStatus.c_str());
        ImGui::Separator();
        ImGui::Spacing();
    }

    // ── Three steps, then where things are ───────────────────────────
    // A newcomer needs an order, not an inventory: get a disk in, know the
    // few keys that are not obvious, then find the rest by its menu.
    ImGui::SeparatorText("1. Put a disk in");
#ifdef __EMSCRIPTEN__
    ImGui::BulletText("File \xe2\x96\xb8 Disk Library opens the bundled images.");
    ImGui::BulletText("File \xe2\x96\xb8 Import disk and boot... takes a disk image from your computer.");
    ImGui::BulletText("Click an empty drive to insert a disk without rebooting.");
    ImGui::TextDisabled("File \xe2\x96\xb8 Automatic resume keeps your disks and changes between visits.");
#else
    ImGui::BulletText("Drop a disk image on this window: .woz .dsk .do .po .nib .2mg .hdv, or a .zip / .7z.");
    ImGui::BulletText("Or File \xe2\x96\xb8 Disk Library, File \xe2\x96\xb8 Open disk from URL...");
    ImGui::BulletText("Or from a terminal: POM2 path/to/game.woz");
    ImGui::TextDisabled("POM2 sends each image to the right drive: Disk II, 3.5\", or hard disk.");
    ImGui::TextDisabled("Disks save by themselves; the write-protect tab is on each drive.");
#endif

    ImGui::Spacing();
    ImGui::SeparatorText("2. The keys that are not obvious");
    ImGui::BulletText("F11  Reset (Ctrl-Reset)          F12  Hard reset");
    ImGui::BulletText("Left Alt  Open-Apple            Right Alt  Solid-Apple");
    ImGui::BulletText("Ctrl+V  paste text as keystrokes    F9  screenshot");
    ImGui::BulletText("F6  hold to rewind (Machine \xe2\x96\xb8 Rewind, Record first)");
    ImGui::BulletText("F1  keyboard shortcuts    F10 or Alt+Enter  full screen");

    ImGui::Spacing();
    ImGui::SeparatorText("3. Where things are");
    ImGui::BulletText("Machine   run, pause, reset, the profile (][ to //c Plus, NTSC or PAL)");
    ImGui::BulletText("Devices   Slot Configuration first, then every card by kind");
    ImGui::BulletText("Display   colour pipeline, CRT settings, the 3D voxel view");
    ImGui::BulletText("View      three layouts: Emulation, Mini-Apple II, Basic Dev");
    ImGui::BulletText("Tools     Debugger, Beam Inspector, memory viewer, paint editors");
    ImGui::BulletText("Help      ROM Status, Report a bug, Thank you");

    ImGui::Spacing();
    ImGui::SeparatorText("Writing your own software?");
    ImGui::TextWrapped(
        "View \xe2\x96\xb8 Layout \xe2\x96\xb8 Basic Dev puts the Debugger beside the screen, "
        "the Watch window under it. In Tools \xe2\x96\xb8 Beam Inspector, tick Beam view and pick "
        "a slow speed (down to 0.1 %%) in the toolbar to watch a frame being drawn; the "
        "debugger takes AppleWin's keys.");

    ImGui::PopTextWrapPos();

    ImGui::Spacing();
    ImGui::Separator();
    if (ImGui::Button("Close")) show(pom2::PanelId::Welcome) = false;
    ImGui::SameLine();
    if (ImGui::Button("About POM2...")) { showAbout = true; }
    ImGui::SameLine();
    if (ImGui::Button("Thank you...")) { showThanks_ = true; }
#ifndef __EMSCRIPTEN__
    // The built-in "Basic" profile (ConfigProfileStore.h), offered where a
    // newcomer looks first; the Open dialog says what it is and restarts.
    // Not in a settings-read-only session (a --kiosk launch, even toggled
    // to the GUI): Machine ▸ Open configuration profile and its palette
    // command are disabled there, and this button was the way round them.
    if (!settingsReadOnly() && pom2::builtinConfigDir() != pom2::userConfigDir()) {
        ImGui::SameLine();
        if (ImGui::Button("Simple setup for beginners"))
            configProfilePickBasic_ = configProfileOpenRequested_ = true;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Restart POM2 in the built-in Basic profile: the standard machine,\n"
                              "the screen large, the drives beside it, no developer tools.\n"
                              "Your own configuration is not changed.");
    }
#endif
    ImGui::End();
}

void MainWindow::renderAboutDialog()
{
    if (!showAbout) return;
    ensureAboutImageLoaded();
    ImGui::SetNextWindowSize(ImVec2(560, 0), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("About POM2", &showAbout, ImGuiWindowFlags_AlwaysAutoResize)) {
        // Photo on the left, all text flowed into a column on the right.
        if (aboutImageTex_ && aboutImageW_ > 0 && aboutImageH_ > 0) {
            // Scale to a sensible width in the dialog while preserving the
            // 800×792 aspect of the original photo (≈ 1:1).
            const float displayW = 220.0f;
            const float displayH = displayW *
                static_cast<float>(aboutImageH_) /
                static_cast<float>(aboutImageW_);
            ImGui::BeginGroup();
            ImGui::Image(static_cast<ImTextureID>(
                             static_cast<intptr_t>(aboutImageTex_)),
                         ImVec2(displayW, displayH));
            ImGui::EndGroup();
            ImGui::SameLine();
        }

        ImGui::BeginGroup();
        // Constrain wrapped text to a fixed column so it stays beside the photo.
        const float textColumnW = 380.0f;
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textColumnW);

        ImGui::Text("POM2 " POM2_VERSION_STRING);
        ImGui::TextUnformatted("An Apple II 8-bit family emulator");
        ImGui::TextDisabled("Apple ][, ][+, //e, //c and //c Plus - NTSC and PAL");
        ImGui::Spacing();
        // The author, as the packaging already names him (Info.plist,
        // the Pi scripts): the About box is the one place a user looks.
        ImGui::TextUnformatted("(c) 2026 Arnaud Verhille (habib256)");
        ImGui::TextDisabled("Free software, GPL-3.0 - github.com/habib256/pom2");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // What POM2 is FOR, and how it decides what is true: the project's
        // rule (CLAUDE.md), not a list of chips.
        ImGui::TextWrapped(
            "POM2 aims to behave exactly like the real machine. The silicon is "
            "the reference: every claim about the hardware in the source is "
            "graded by its evidence, from a measurement on a real machine down "
            "to an admitted unknown, and a lower grade never overrules a higher "
            "one.");
        ImGui::Spacing();
        ImGui::TextWrapped(
            "It is also a tool for writing new Apple II software: a debugger "
            "with AppleWin's keys, a beam view, slow motion, a screen "
            "inspector, paint and sprite editors, and host tools for disk "
            "images.");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::TextUnformatted("It stands on the work of other emulators:");
        ImGui::BulletText("MAME - the hardware models POM2 ports and cites");
        ImGui::BulletText("AppleWin - Uthernet II, mouse card, NTSC colours, its debugger's habits");
        ImGui::BulletText("OpenEmulator - the composite NTSC shader");
        ImGui::BulletText("AccurApple - logic-analyser traces of a real PAL //e");
        ImGui::BulletText("apple2js, web-a2e, izapple2, Casso, Virtual ][, MicroM8");
        ImGui::Spacing();
        ImGui::TextWrapped(
            "and on Jim Sather's books, the test suites of Tom Harte and Klaus "
            "Dormann, and the demos French Touch tuned on real machines.");
        ImGui::Spacing();
        if (ImGui::Button("Thank you: everyone, by name...")) showThanks_ = true;
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::TextDisabled("F11 Reset   F12 Hard reset   F9 Screenshot   Ctrl+Shift+P Commands");

        ImGui::PopTextWrapPos();
        ImGui::EndGroup();

        ImGui::Spacing();
        if (ImGui::Button("Close")) showAbout = false;
    }
    ImGui::End();
}

void MainWindow::renderTapeFileDialogs()
{
    auto pathInput = [](const char* label) {
        ImGui::TextUnformatted(label);
    };

    if (cassetteDeck->loadDialogOpen) {
        ImGui::OpenPopup("Load Tape");
        cassetteDeck->loadDialogOpen = false;
    }
    if (ImGui::BeginPopupModal("Load Tape", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        pathInput("Tape file path (.aci / .wav / .mp3 / .ogg / .flac)");
        pom2::filePathInput("##LoadPath", cassetteDeck->dialogPath);

        pom2::browseFilePath(false, "Load tape", "aci,wav,mp3,ogg,flac", cassetteDeck->dialogPath);

        // Quick list of cassettes/ directory contents (one click → fill).
        // Through the shared cached listing: a modal re-renders every frame,
        // and this rescanned the folder each time with the THROWING
        // filesystem overloads — a directory that goes away mid-walk threw
        // out of the middle of an ImGui frame. See MainWindow::mediaDirListing.
        {
            const auto& listing = mediaDirListing(
                "cassettes",
                { "cassettes", "../cassettes", "../../cassettes" },
                { ".aci", ".wav", ".mp3", ".ogg", ".flac" },
                /*recursive=*/false);
            if (!listing.dir.empty()) {
                ImGui::Separator();
                ImGui::TextDisabled("%s/", listing.dir.c_str());
                for (const auto& row : listing.entries) {
                    if (ImGui::Selectable(row.name.c_str()))
                        cassetteDeck->dialogPath = row.path;
                }
            }
        }

        ImGui::Separator();
        if (ImGui::Button("Load", ImVec2(120, 0))) {
            if (controller->loadTape(cassetteDeck->dialogPath)) {
                tapeStatusMessage = "Tape loaded: " + cassetteDeck->dialogPath;
            } else {
                tapeStatusMessage = "Load failed: " + controller->cassette().getLastError();
            }
            tapeStatusUntil = lastFrameTime + 5.0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    if (cassetteDeck->saveDialogOpen) {
        ImGui::OpenPopup("Save Tape");
        cassetteDeck->saveDialogOpen = false;
    }
    if (ImGui::BeginPopupModal("Save Tape", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        pathInput("Output file path (.aci or .wav)");
        pom2::filePathInput("##SavePath", cassetteDeck->dialogPath);

        pom2::browseFilePath(true, "Save tape", "aci,wav", cassetteDeck->dialogPath);

        ImGui::Separator();
        if (ImGui::Button("Save", ImVec2(120, 0))) {
            if (controller->saveTape(cassetteDeck->dialogPath)) {
                tapeStatusMessage = "Tape saved: " + cassetteDeck->dialogPath;
            } else {
                tapeStatusMessage = "Save failed: " + controller->cassette().getLastError();
            }
            tapeStatusUntil = lastFrameTime + 5.0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // The transient tapeStatusMessage (disk load / boot / eject / screenshot
    // / paste …) is now surfaced in the bottom status bar (renderStatusBar),
    // right-aligned and auto-expiring via tapeStatusUntil — no separate
    // floating overlay.
}
