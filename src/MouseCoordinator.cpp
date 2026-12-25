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

#include "MouseCoordinator.h"

#include "EmulationController.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "IIcMouse.h"
#include "SlotBus.h"

namespace pom2 {
namespace {

void copyAppleWin(MouseCoordinator::AppleWinSnapshot& out,
                  const MouseCardAppleWin::DebugSnapshot& in)
{
    out.iX = in.iX;
    out.iY = in.iY;
    out.nX = in.nX;
    out.nY = in.nY;
    out.iMinX = in.iMinX;
    out.iMaxX = in.iMaxX;
    out.iMinY = in.iMinY;
    out.iMaxY = in.iMaxY;
    out.bBtn0 = in.bBtn0;
    out.bBtn1 = in.bBtn1;
    out.bPrevBtn0 = in.bPrevBtn0;
    out.bPrevBtn1 = in.bPrevBtn1;
    out.byMode = in.byMode;
    out.byState = in.byState;
    out.by6821A = in.by6821A;
    out.by6821B = in.by6821B;
    out.hostDrained = in.hostDrained;
    out.buffPos = in.buffPos;
    out.dataLen = in.dataLen;
    out.lastCmd = in.lastCmd;
}

} // namespace

MouseCoordinator::Snapshot MouseCoordinator::capture() const
{
    Snapshot snapshot;
    auto state = controller_.lockState();
    auto& bus = state.memory().slotBus();

    IIcMouse* iic = nullptr;
    MouseCard* mame = nullptr;
    MouseCardAppleWin* appleWin = nullptr;
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        auto* peripheral = bus.peripheral(slot);
        if (auto* native = dynamic_cast<IIcMouse*>(peripheral)) {
            snapshot.iicPlugged = true;
            iic = native;
        } else if (auto* mameCard = dynamic_cast<MouseCard*>(peripheral)) {
            snapshot.mamePlugged = true;
            mame = mameCard;
        } else if (auto* appleWinCard =
                       dynamic_cast<MouseCardAppleWin*>(peripheral)) {
            snapshot.appleWinPlugged = true;
            appleWin = appleWinCard;
        }
    }

    if (iic) {
        snapshot.kind = Kind::IIc;
        snapshot.slot = iic->getSlot();
    } else if (appleWin) {
        snapshot.kind = Kind::AppleWin;
        snapshot.slot = appleWin->getSlot();
        copyAppleWin(snapshot.appleWin, appleWin->debugSnapshot());
        snapshot.appleWin.hostDrained = snapshot.appleWin.hostDrained && !controller_.hostMousePending();
    } else if (mame) {
        snapshot.kind = Kind::Mame;
        snapshot.slot = mame->getSlot();
    }

    if (snapshot.slot > 0 && snapshot.slot < SlotBus::kSlotCount) {
        // The six mouse screen holes live in text page 1 ($0478/$0578/$04F8/
        // $05F8/$0778/$07F8 + slot, [C] 341-0270-C), and on a //e that page is what
        // 80STORE + PAGE2 moves to AUX: the firmware writes them through the
        // CPU view, so under a mouse-driven 80-column program `peekMainRam`
        // was reading a stale main-bank copy and the Mouse Inspector showed
        // a cursor frozen at whatever was there before the switch. Read the
        // same view the CPU reads — `peekCpuView` resolves the paging with
        // no side effects (Memory.h: no soft switch, no INTC8ROM latch, no
        // $C800 claim).
        auto& memory = state.memory();
        snapshot.holes.xLo = memory.peekCpuView(
            static_cast<std::uint16_t>(0x0478 + snapshot.slot));
        snapshot.holes.xHi = memory.peekCpuView(
            static_cast<std::uint16_t>(0x0578 + snapshot.slot));
        snapshot.holes.yLo = memory.peekCpuView(
            static_cast<std::uint16_t>(0x04F8 + snapshot.slot));
        snapshot.holes.yHi = memory.peekCpuView(
            static_cast<std::uint16_t>(0x05F8 + snapshot.slot));
        snapshot.holes.status = memory.peekCpuView(
            static_cast<std::uint16_t>(0x0778 + snapshot.slot));
        snapshot.holes.mode = memory.peekCpuView(
            static_cast<std::uint16_t>(0x07F8 + snapshot.slot));
    }

    if (iic && snapshot.kind == Kind::IIc) {
        snapshot.iic.settled = iic->settled() && !controller_.hostMousePending();
        if (snapshot.slot == 4 || snapshot.slot == 7) {
            // Column 5 on both ROMs: the //c+ moves the cursor and mode
            // holes to port 7 but keeps the clamp window where the //c has
            // it (measured under A2DeskTop on each).
            auto& memory = state.memory();
            // MAIN memory, not the CPU's view: the //c firmware keeps these
            // in the main screen holes — [B] Apple IIc Technical Reference
            // (2nd ed.), its interrupt handler forces main memory and PAGE2
            // off "so that main screen holes are accessible"; [C] the ROM
            // writes $047D/$057D/$067D/$077D. Read through the CPU view,
            // 80STORE + PAGE2 handed back AUX and the sync aimed at garbage
            // (Technical Note #7's "auxiliary" is wrong for the //c).
            auto hole = [&](std::uint16_t base) {
                return int(memory.peekMainRam(
                    static_cast<std::uint16_t>(base + 5)));
            };
            // [B] Apple II Mouse Technical Note #7, "Mouse Clamping" (Nov 1988),
            // § Apple IIc — the authoritative map, fetched and read
            // 2026-11-01 from the Technical Notes archive:
            //     $47D MinXL   $67D MaxXL
            //     $4FD MinYL   $6FD MaxYL
            //     $57D MinXH   $77D MaxXH
            //     $5FD MinYH   $7FD MaxYH
            // (the note's own table prints the two Max high bytes as $67D /
            // $6FD, which duplicates the low-byte column; $77D / $7FD is the
            // only reading consistent with four 16-bit values.) These are the
            // four pairs below, at index 5, exactly.
            //
            // Do NOT "correct" this against the Csa2 FAQ's clamp description
            // or Apple's $0478/$04F8 pair: those are the APPLEMOUSE CARD's
            // holes, which TN #7 documents in a SEPARATE section — the card
            // has no clamp-read call at all and uses the $Cn1A entry point
            // with a $578 byte window. A 2026-11-01 sweep flagged this as
            // POM2's single highest-value unknown on the strength of that
            // comparison; the note settles it in POM2's favour and no
            // hardware capture is needed.
            snapshot.iic.clampKnown = true;
            snapshot.iic.minX = hole(0x0478) | (hole(0x0578) << 8);
            snapshot.iic.minY = hole(0x04F8) | (hole(0x05F8) << 8);
            snapshot.iic.maxX = hole(0x0678) | (hole(0x0778) << 8);
            snapshot.iic.maxY = hole(0x06F8) | (hole(0x07F8) << 8);
        }
    }
    return snapshot;
}

int MouseCoordinator::routeHost(std::uint8_t rawX, std::uint8_t rawY,
                                bool button)
{
    // The controller routes it: a recording of host input keeps it, at the
    // cycle it is applied (EmulationController_Input.cpp).
    auto state = controller_.lockState();
    return controller_.routeHostMouseLocked(rawX, rawY, button);
}

int MouseCoordinator::routeHostDelta(int dx, int dy, bool button,
                                     std::uint8_t& x, std::uint8_t& y)
{
    auto state = controller_.lockState();
    const auto live = controller_.lastHostMouseLocked();
    x = static_cast<std::uint8_t>(live.x + dx);
    y = static_cast<std::uint8_t>(live.y + dy);
    return controller_.routeHostMouseLocked(x, y, button);
}

} // namespace pom2
