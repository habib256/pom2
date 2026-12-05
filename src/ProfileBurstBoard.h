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

// Which motherboard's colour-burst gate a profile's display gets
// (Apple2Display::BurstBoard, ColourBurst.h BurstRules). One rule for every
// host that builds a display for a machine: the desktop's profile switch
// (MainWindow_Slots.cpp, by profile) and the SDK facade (Pom2Core.cpp, by
// board), through which the libretro core and pom2_corpus render.

#ifndef POM2_PROFILE_BURST_BOARD_H
#define POM2_PROFILE_BURST_BOARD_H

#include "Apple2Display.h"
#include "SystemProfile.h"

namespace pom2 {

/// The board itself: the 1977 ][ (before Revision 7) or the //e's rule — the
/// evidence and its grades are on burstBoardFor below. The
/// SDK names its board this way (Machine::AppleII, CoreConfig::burstBoard),
/// not through a profile, so that a change of the ][+ profile's board below
/// cannot move every SDK //e and //c with it.
inline Apple2Display::BurstBoard burstBoardOf(bool appleIIBeforeRevision7)
{
    return appleIIBeforeRevision7 ? Apple2Display::BurstBoard::IIPreRev7
                                  : Apple2Display::BurstBoard::IIe;
}

/// [B] Sather, *Understanding the Apple II* pp. 8-5, 8-11 (OCR text):
/// Revision 7 moved the burst window ("The COLOR BURST equation was changed
/// from COLOR REFERENCE' • HBL • H4 • H2' to COLOR REFERENCE' • HBL • H3 • H2",
/// p. 8-11); the 1977 ][ predates it (DEV.md § Colour burst per scanline).
/// [F] The ][+ is taken as Revision 7 or later, and the //c and //c+ are
/// assumed to share the //e's numbers (ColourBurst.h): a 1983 book on the ][
/// does not cover the //c. A profile names a model, not a board revision: a ][
/// or a ][+ built on another revision than this rule assumes would want
/// another one (Revision 0 has no killer at all, kBurstIIRev0). Settled by: a
/// board-revision setting, and for the //c its Technical Reference's video
/// timing or a scope.
inline Apple2Display::BurstBoard burstBoardFor(SystemProfile p)
{
    return burstBoardOf(p == SystemProfile::AppleII);
}

} // namespace pom2

#endif // POM2_PROFILE_BURST_BOARD_H
