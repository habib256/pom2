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

// PaintDisplayHold — the ONE place the Paint and Text editors change what the
// running machine displays: the opt-in "Keep this page on screen" hold
// (hgrpaint::PageHold), on the live machine's soft switches.
//
// The editors EDIT pages. Picking a page or a mode in either of them writes
// no switch (IHgrPaintHost.h): the screen, and the switches a program reads
// back — $C018 80STORE, $C01A TEXT, $C01B MIXED, $C01C PAGE2, $C01D HIRES,
// $C01F 80COL, $C07F DHIRES — stay the program's. Until 2026-12-22 every pick
// wrote them, and on a program that sets its mode once the editor's mode
// stayed on the Apple II screen (Grouik's report).
//
// Armed, the hold:
//   * writes only on a LOSS (the page is not the one scanned) and only the
//     switches that differ from the pick (hgrpaint::pickSwitches) — no write
//     of a value already there (POM2's Le Chat Mauve model takes every AN3
//     and 80COL access to its mode FIFO);
//   * keeps, before each write, what the PROGRAM had set
//     (hgrpaint::HeldDisplay), and on release (untick, the window closed or
//     hidden) puts exactly those switches back — what the program last set,
//     not the screen as it was when the hold was armed;
//   * after a restart (a reset, a profile switch, a session or snapshot load,
//     a rewind, Step Back: MachineRestartEpoch.h) writes nothing: the
//     machine's state is then the restart's.
// Every write is a change by hand (EmulationController::noteChangedByHand): a
// replay barrier, and the end of an input recording or playback — which is
// why the hold does not act while one runs. A release that has something to
// put back writes it even then: the user let go, and the program's display
// is owed back; the recording ends, saying the machine was changed by hand.
//
// Header-only so that a test can run exactly this code over a real
// EmulationController without linking Pom2HgrPaintHost.cpp (which needs GL
// and the native file dialog): paint_editor_display.

#ifndef POM2_PAINT_DISPLAY_HOLD_H
#define POM2_PAINT_DISPLAY_HOLD_H

#include "EmulationController.h"
#include "MachineRestartEpoch.h"
#include "Memory.h"
#include "hgrpaint/HgrPaintModel.h"
#include "hgrpaint/IHgrPaintHost.h"

#include <cstdint>
#include <string>

namespace pom2 {

class PaintDisplayHold {
public:
    using HoldResult = hgrpaint::IHgrPaintHost::HoldResult;

    explicit PaintDisplayHold(EmulationController* emu) : emu_(emu) {}

    /// The switches as the machine has them. State lock held.
    static hgrpaint::DisplaySwitches switchesOf(const Memory& mem)
    {
        const Memory::DisplayState d = mem.getDisplayState();
        hgrpaint::DisplaySwitches s;
        s.text = d.textMode;
        s.mixed = d.mixedMode;
        s.page2 = d.page2;
        s.hires = d.hiRes;
        s.col80 = d.eightyCol;
        s.dhgr = d.dhgr;
        s.store80 = d.eightyStore;
        return s;
    }

    /// IHgrPaintHost::holdShownPage, under ONE lock: look, and write only on
    /// a loss, while the machine runs free.
    HoldResult hold(int mode, bool page2, bool col80, uint64_t restartsAtArm, std::string& why)
    {
        if (!emu_) { why = "no machine"; return HoldResult::Suspended; }
        auto st = emu_->lockState();
        Memory& mem = st.memory();
        // Every restart bumps the count under this same lock (the reset paths
        // and noteTimeJump all run with it held), so a restart between the
        // editor's check and this write cannot slip through (r5 paint 4).
        const uint64_t restarts = machineRestartEpoch().load(std::memory_order_relaxed);
        if (restarts != restartsAtArm) {
            why = "the machine restarted";
            return HoldResult::Suspended;
        }
        // A ][ / ][+ has no double modes: nothing to show, nothing to write.
        if ((mode == 2 || mode == 3) && !mem.isIIE()) {
            why = "this machine has no double hi-res / lo-res";
            return HoldResult::Suspended;
        }
        // Shown: not one write, whatever else holds (looked at first).
        const hgrpaint::DisplaySwitches live = switchesOf(mem);
        if (hgrpaint::shownPageLoss(mode, page2, col80, live.text, live.hires, live.page2, live.col80,
                                    live.dhgr, live.store80, mem.isIIE()) == hgrpaint::ShownPageLoss::None)
            return HoldResult::NotNeeded;
        if (emu_->rewindScrubbing()) { why = "a rewind scrub owns the machine"; return HoldResult::Suspended; }
        // A stopped program flips nothing, and Step Back / Run Back run with
        // the machine stopped (EmulationController.h, rewind section).
        if (emu_->getMode() != EmulationController::Mode::Running) {
            why = "the machine is stopped";
            return HoldResult::Suspended;
        }
        if (emu_->inputJournalMode() != EmulationController::InputJournalMode::Off) {
            why = "an input recording or playback runs (a switch written by hand would end it)";
            return HoldResult::Suspended;
        }
        held_.beforeWrite(live, restarts);
        emu_->noteChangedByHand();     // a Step Back must not silently undo the editor's write
        writeLocked(mem, hgrpaint::pickSwitches(mode, page2, col80, live, mem.isIIE()));
        held_.afterWrite(switchesOf(mem));
        return HoldResult::Applied;
    }

    /// IHgrPaintHost::releaseShownPage: the program's switches back, or
    /// nothing after a restart, or when the hold never wrote.
    void release()
    {
        if (!emu_) return;
        auto st = emu_->lockState();
        Memory& mem = st.memory();
        hgrpaint::DisplaySwitches to;
        if (!held_.release(switchesOf(mem), machineRestartEpoch().load(std::memory_order_relaxed), to))
            return;
        emu_->noteChangedByHand();
        writeLocked(mem, to);
    }

    /// Whether a record is kept (the hold wrote, and has not let go).
    bool holding() const { return held_.active; }

private:
    // The switches of `to` that differ from the machine's, written as a
    // program would write them. 80STORE off goes first: under 80STORE, PAGE2
    // switches page 1 between main and aux RAM instead of picking the page
    // scanned ([B] Sather, Understanding the Apple IIe, Table 8.7 p. 8-21;
    // Apple IIe Technical Reference, 80STORE — HgrPaintModel.h
    // pagePickNeeds80StoreOff). A ][ / ][+ has no 80COL, DHIRES or 80STORE:
    // never written there. Unattributed: the video events name no
    // instruction. State lock held.
    static void writeLocked(Memory& mem, const hgrpaint::DisplaySwitches& to)
    {
        const hgrpaint::DisplaySwitches now = switchesOf(mem);
        const bool iie = mem.isIIE();
        mem.setUnattributedAccess(true);
        if (iie && now.store80 && !to.store80) mem.memWrite(0xC000, 0);   // 80STORE off
        if (now.text != to.text)   mem.memWrite(to.text ? 0xC051 : 0xC050, 0);     // TEXT / GRAPHICS
        if (now.mixed != to.mixed) mem.memWrite(to.mixed ? 0xC053 : 0xC052, 0);   // MIXED
        if (now.page2 != to.page2) mem.memWrite(to.page2 ? 0xC055 : 0xC054, 0);   // PAGE2
        if (now.hires != to.hires) mem.memWrite(to.hires ? 0xC057 : 0xC056, 0);   // HIRES / LORES
        if (iie) {
            if (now.col80 != to.col80) mem.memWrite(to.col80 ? 0xC00D : 0xC00C, 0);   // 80COL
            if (now.dhgr != to.dhgr)   mem.memWrite(to.dhgr ? 0xC05E : 0xC05F, 0);    // DHIRES on / off
            if (!now.store80 && to.store80) mem.memWrite(0xC001, 0);                 // 80STORE on (a release)
        }
        mem.setUnattributedAccess(false);
    }

    EmulationController* emu_;
    hgrpaint::HeldDisplay held_;    // read and written under the state lock only
};

} // namespace pom2

#endif // POM2_PAINT_DISPLAY_HOLD_H
