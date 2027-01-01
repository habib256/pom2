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

#pragma once

// Open-Apple / Solid-Apple latch arbitration — who gets to press $C061/$C062.
//
// One concern: POM2 has TWO things pressing the same two wires, and each must
// be able to press and release without disturbing the other.
//
//   • the host keyboard's Left / Right Alt, as `HostAltKeys` publishes them
//     (`MainWindow::applyHostAlt`, from `onKey` and once a frame);
//   • the on-screen Apple //e keyboard's OPEN-APPLE / SOLID-APPLE latches,
//     which the panel republishes every frame because the Apple keys are
//     LEVELS, not events (the firmware reads bit 7 of the switch, so a level
//     has to be held for as long as the key is down).
//
// Never let a source assign the shared latch directly: the panel runs every
// frame, and `keyboardPanel` is never destroyed once built, so even its
// *closed* branch would clear the host's Alt 60x/s for the rest of the
// session — Open-Apple+Ctrl+Reset stops cold-booting and //e titles lose
// buttons 0/1. That looks like an emulator fault, because `Memory::memRead`
// ORs the paddle buttons in on the same case and a real joystick still works.
//
// So the sources are held apart and OR'd at the point of use: no writer can
// express "and release the other one". Header-only and emulator-free, so the
// rules stay pinnable by a headless test (`tests/apple_key_latch_test.cpp`)
// that links no windowing stack — same contract as `MouseGrab.h`.

namespace pom2 {

/// The two Apple keys, tracked per source. `openApple()` / `solidApple()` are
/// what reaches `Memory::setOpenAppleKey` / `setSolidAppleKey`.
struct AppleKeyLatch {
    // Host Left Alt / Right Alt: the levels HostAltKeys publishes (set on each change).
    bool hostOpen   = false;
    bool hostSolid  = false;
    // The on-screen keyboard's latches. Republished every frame while its
    // window is open, dropped when it closes.
    bool panelOpen  = false;
    bool panelSolid = false;

    /// Either source alone is enough to hold the wire down: a mouse has one
    /// pointer, so a user may well combine them (latch Open-Apple, then hold Ctrl on the host).
    constexpr bool openApple()  const { return hostOpen  || panelOpen;  }
    constexpr bool solidApple() const { return hostSolid || panelSolid; }

    /// Host Alt edge. Touches only the host half.
    constexpr void setHost(bool open, bool solid) {
        hostOpen = open;  hostSolid = solid;
    }

    /// The on-screen keyboard's latches for this frame. Touches only the
    /// panel half.
    constexpr void setPanel(bool open, bool solid) {
        panelOpen = open; panelSolid = solid;
    }

    /// The keyboard window closed: its latches are gone with the UI that
    /// showed them as down (nothing left to un-latch them with). The host's
    /// Alt is NOT a casualty of that — it has its own release edge.
    constexpr void releasePanel() { panelOpen = false; panelSolid = false; }
};

} // namespace pom2
