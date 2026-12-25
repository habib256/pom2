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

// FourPlayCard — see the header. Port of MAME `4play.cpp`.

#include "FourPlayCard.h"

namespace pom2 {

FourPlayCard::FourPlayCard(int slot)
    : slot_(slot)
{
    releaseAll();
}

uint8_t FourPlayCard::pack(const Player& p)
{
    // [B] Lukazi's RevB page (layout in FourPlayCard.h); [D] MAME
    // `4play.cpp:41-50 @ mame0289`. Bit 5 is always set: "Not Used (always
    // high)", MAME's one `IP_ACTIVE_LOW` line.
    uint8_t v = kUnused;
    if (p.up)      v |= kUp;
    if (p.down)    v |= kDown;
    if (p.left)    v |= kLeft;
    if (p.right)   v |= kRight;
    if (p.button1) v |= kButton1;
    if (p.button2) v |= kButton2;
    if (p.button3) v |= kButton3;
    return v;
}

void FourPlayCard::setPlayer(int player, const Player& p)
{
    if (player < 0 || player >= kPlayers) return;
    state_[static_cast<std::size_t>(player)].store(pack(p), std::memory_order_relaxed);
}

void FourPlayCard::releaseAll()
{
    for (auto& s : state_) s.store(kIdle, std::memory_order_relaxed);
}

void FourPlayCard::onReset()
{
    // A reset does not unplug anybody's joystick — the card has no state of
    // its own to clear (MAME's `device_start` is empty and there is no
    // `device_reset`). Left explicit so the absence reads as a decision.
}

// [B] RevB schematic (FourPlayCard.h): only A0 and A1 are decoded, so the four
// players repeat through $C0n0-$C0nF. [D] Two emulators drive offsets 0-3 only:
// AppleWin FourPlay.cpp:133-134 @ d3c98bae (then the floating bus), MAME
// 4play.cpp:123-140 @ mame0289 (then $FF).
uint8_t FourPlayCard::deviceSelectRead(uint8_t low4)
{
    return state_[low4 & 0x03].load(std::memory_order_relaxed);
}

} // namespace pom2
