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
#include "AbstractionLevels_ImGui.h"
#include "Ccs7710Card.h"
#include "Dan2Card.h"
#include "DevicePanelCoordinator.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "Logger.h"
#include "MouseCoordinator.h"
#include "PrinterCoordinator.h"
#include "ProfileSwitch.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "SettingRebuild.h"
#include "SlotBus.h"
#include "SmartPortCard.h"
#include "StorageCoordinator.h"
#include "SuperSerialCard.h"
#include "SystemProfile.h"
#include "imgui.h"

#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>

void MainWindow::applyFirmwareToggle(const char* key, const char* value)
{
    // The rebuild reseeds Slot Configuration's draft from the new machine:
    // staged edits would vanish without a word. The menus grey these rows
    // while edits are staged; this refusal covers every caller.
    if (refuseRebuildOverStagedSlots()) return;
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
    bool diskIIBitLss = false, smartPortLironRom = false, iicRom255 = false;
    {
        auto st = controller->lockState();
        for (int s = 1; s < SlotBus::kSlotCount; ++s)
            occupied[static_cast<std::size_t>(s)] = st.memory().slotBus().isPlugged(s);
        if (auto* d = primaryDiskII())        diskIIBitLss      = d->usingBitLss();
        if (auto* sp = primarySmartPortCard()) smartPortLironRom = sp->isLironRomLoaded();
        iicRom255 = st.memory().isIIcRom255();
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
        // Only ROM 255 (16 KB) needs the stub: a 32 KB //c or a //c+ serves
        // slot 5 with its own firmware as soon as a unit holds media
        // (Memory.cpp, `armOk`; IIcClassProfile::servesExternalSmartPort).
        row("iicsp", iicRom255 ? Live::Active : Live::NotPlugged,
            iicRom255 ? "Armed only by an explicit boot from slot 5; every "
                        "reset disarms it."
            : iicClass ? "This machine's own firmware serves slot 5." : "");
        // The //c+'s on-board IWM, or the one on a Liron card.
        row("iwm", activeProfile == pom2::SystemProfile::AppleIIcPlus ||
                   plugged("liron")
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
    row("ssi263", (plugged("echoplus") || plugged("mockingboard_c") ||
                   plugged("phasor"))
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
    row("mcms", plugged("mcms1") && plugged("mcms2") ? Live::Active : Live::NotPlugged);
    row("sam", (plugged("sam") || plugged("megaaudio_sam")) ? Live::Active : Live::NotPlugged);
    // The socket accelerators sit under the CPU, not in a slot.
    row("zipchip",  controller->zipChipInstalled()  ? Live::Active : Live::NotPlugged);
    // A //e part: elsewhere it stays in the socket, inert (Memory::activeAccel).
    const bool fastHere = pom2::fastChipFits(activeProfile);
    row("fastchip", controller->fastChipInstalled() && fastHere ? Live::Active : Live::NotPlugged,
        controller->fastChipInstalled() && !fastHere
            ? "In the socket, but this machine does not decode it." : "");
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
        t.low.label    = "MAME — the M68705 MCU executes its program ROM";
        t.low.level    = pom2::AbsLevel::L0;
        t.low.available = have("roms/mouse_341-0270-c.bin") &&
                          have("roms/mouse_341-0269.bin");
        t.low.blockedBy = "both roms/mouse_341-0270-c.bin (slot EPROM) and "
                          "roms/mouse_341-0269.bin (MCU program ROM) are needed";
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
