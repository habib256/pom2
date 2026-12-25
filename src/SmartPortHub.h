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

// SmartPortHub — //c+ drive-selection hub between the IWM, the MIG,
// and the drives: the internal 3.5", two external 3.5" and the two 5.25"
// on slot 6 — BOTH of which are external on a //c+, whose only internal
// drive is the 3.5" ([B] Apple TIL 03435, "Apple IIc Plus: External Drive
// Configurations", 1988: "First external 5.25" slot 6 drive 1 … Second
// external 5.25" slot 6 drive 2"). Port of MAME `apple2e.cpp:743-784 @ mame0289
// apple2e_state::recalc_active_device` plus the surrounding `phases_w
// / devsel_w / sel35_w` host callbacks.
//
// State inputs ([D] mirrored from MAME `apple2e_state`, apple2e.cpp:635-741 @ mame0289):
//   m_devsel    — IWM control bit 5 derived (1 or 2 when active, 0 idle)
//   m_35sel     — MIG $CE40/$CE60 toggle (3.5" daisy-chain select)
//   m_intdrive  — MIG $CC80-$CC9F set / $CCC0-$CCDF clear (internal drive select; MAME apple2e.cpp:672-685 @ mame0289)
//   m_hdsel     — MIG $CE40/$CE60 read-side head select
//
// Drive routing table ([D] MAME apple2e.cpp:745-776 @ mame0289; its "internal"/"external" 5.25"
// names are the //c's — on a //c+ floppy[0] is the FIRST EXTERNAL 5.25",
// slot 6 drive 1, per TIL 03435):
//
//   devsel  35sel  intdrive   →  selected slot
//   ─────────────────────────────────────────
//      1       0       *      →  floppy[0]  (5.25" S6D1; //c+: 1st external)
//      1       1       *      →  floppy[3]  (3.5"  external #1)
//      2       *       1      →  floppy[2]  (3.5"  internal)   ← //c+ on-board
//      2       0       0      →  floppy[1]  (5.25" S6D2; 2nd external)
//      2       1       0      →  floppy[4]  (3.5"  external #2; MAME: null)
//
// The hub maintains the three Sony drive pointers (the two 5.25" stay with
// DiskIICard) and recalculates the active
// drive on any of the state inputs changing. The active drive's
// `seekPhaseW` and `ssW` receive the IWM strobes. The IWM's `setFloppy`
// gets the new target so its bit-cell walker drains/restarts at the
// transition.
//
// This file:
//   * Tracks state + active 3.5" routing for Sony35Drive sense reads.
//   * Forwards IWM phases callback to the active 3.5" drive.
//   * The 3.5" data path is the IWM's own bit-cell walker on the selected
//     Sony35Drive (7.16 MHz clock; the //c+ boots its internal bay through it
//     — iicplus_boot35). The IWM's `setFloppy(DiskImage*)` keeps the 5.25"
//     on DiskIICard's LSS.

#ifndef POM2_SMARTPORT_HUB_H
#define POM2_SMARTPORT_HUB_H

#include <cstdint>

namespace pom2 {

class IWMDevice;
class Sony35Drive;

class SmartPortHub
{
public:
    SmartPortHub();

    /// Wire the IWM. The hub installs `phasesCb` and `devselCb` on
    /// the device so it can forward strobes to the active drive.
    void attach(IWMDevice* iwm);

    /// Mount the internal Sony and up to two external Sony drives.
    /// External drives may be nullptr if not configured.
    void setSony35(Sony35Drive* internal, Sony35Drive* external, Sony35Drive* external2 = nullptr);

    Sony35Drive* internal35() const { return drive35Internal_; }
    Sony35Drive* external35() const { return drive35External_; }

    Sony35Drive* external35Second() const { return drive35External2_; }

    /// MIG state setters (called from Memory::migWrite / migRead).
    void setMig35Sel(bool sel35);
    void setMigIntDrive(bool intDrive);
    void setMigHdSel(bool hdSel);

    // NOTE deliberately no motor-broadcast helper here: [D] MAME's IWM fires
    // `mon_w` on m_cur_floppy ONLY, and moves the motor with the
    // selection in `set_floppy` (iwm.cpp:99-115 @ mame0289) — POM2 mirrors that in
    // IWMDevice::setSony35/notifyMonW. A previous `onIwmMotor` that
    // forwarded motor state to BOTH Sony drives made an idle external
    // drive report /MOTORON "running" and broke the //c+ firmware's
    // boot drive-scan.

    /// True when the currently-active drive is one of the 3.5" Sony
    /// drives (otherwise the active drive is a 5.25" Disk II under
    /// DiskIICard's control).
    bool active35Selected() const { return active35Selected_; }
    /// The MIG's external-3.5" select (a write to $CE40 sets it, $CE60 clears
    /// it — POM2's polarity, from the //c+ ROM), as last pushed.
    bool mig35Sel() const { return sel35_; }

    /// Pointer to the active 3.5" drive (nullptr if no 3.5" drive is
    /// active OR none is mounted in the resolved slot).
    Sony35Drive* active35() const { return active35_; }

    /// Drop selection and stop the drives after IWM reset. A cold boot
    /// starts fresh mechanisms. F12 leaves their track and latch intact.
    void reset(bool powerCycle = true);
    /// Ctrl-Reset. The MIG's selection is dropped, as the profile drops its
    /// own copy (IIcClassProfile::onResetSoftSwitches), but nothing else:
    /// a Sony drive has no RESET line on its connector, and the IWM is not
    /// reset either (MAME `reset_w` touches no floppy state), so the drives
    /// keep head and motor and the routing is recomputed from the devsel
    /// the IWM is still driving. The former reset sent the heads to track 0
    /// under a running ProDOS, and left the hub at devsel 0 with the IWM at
    /// 2 — its callback fires on a change only, so the internal drive was
    /// unreachable until the next motor cycle (bug hunt 2026-10-25).
    void warmReset();

private:
    IWMDevice*   iwm_              = nullptr;
    Sony35Drive* drive35Internal_  = nullptr;
    Sony35Drive* drive35External_  = nullptr;
    Sony35Drive* drive35External2_ = nullptr;

    // Latched MIG / IWM state.
    uint8_t devsel_     = 0;       // 1 / 2 when active, 0 idle
    bool    sel35_      = false;
    bool    intDrive_   = false;
    bool    hdSel_      = false;

    bool         active35Selected_ = false;
    Sony35Drive* active35_         = nullptr;

    void recalcActiveDevice();
    void onIwmPhases(uint8_t phases);
    void onIwmDevsel(uint8_t devsel);
};

}  // namespace pom2

#endif // POM2_SMARTPORT_HUB_H
