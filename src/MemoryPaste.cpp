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

// Memory — the $C000 read, and the line-at-a-time paste behind it.
//
// After a pasted Return the Keyboard holds the rest of the paste
// (Keyboard::pasteHeld). The line counts as taken once the text screen has
// stopped changing for 0.1 s of machine time — software echoes what it
// reads — or after 2 s whatever the screen does (a program that prints
// all the time). Machine time is the crystal's (Memory::videoNow), so an
// accelerator does not shorten either. The screen is the text page 1 in
// main and aux memory, hashed every 8192 cycles while the guest polls $C000; nothing runs
// when no paste is held, nor without a CPU (no time). sbabcoc's ReplicApple2Plus TypingFeeder: the same
// 0.1 s / 2 s, found on the SoftCard II CP/M's 256-byte type-ahead ring.

#include "Memory.h"

#include "CpuClock.h"

namespace {
constexpr uint64_t kSampleCycles = 8192;
constexpr uint64_t kSettleCycles = POM2_CPU_CLOCK_HZ / 10;   // 0.1 s
constexpr uint64_t kMaxWaitCycles = 2 * POM2_CPU_CLOCK_HZ;   // 2 s
} // namespace

// The keyboard encoder's auto-repeat (Keyboard.h § Auto-repeat): a key
// pressed since the last CPU slice starts its delay now, on the beam's clock.
// Once per slice (EmulationController::runCpuSlice); one relaxed load when no
// key is being pressed. The //e repeats on the third 16-frame edge, the //c
// on the fourth; a ][ / ][+ not at all.
void Memory::stampKeyRepeat()
{
    if (!keyboard_.repeatStampDue()) return;
    keyboard_.stampRepeat(videoNow(),
                          static_cast<uint64_t>(pom2VideoTiming(videoStandard()).cyclesPerFrame),
                          !iieMode ? 0 : (isIIcClass() ? 4 : 3));
}

uint8_t Memory::readKeyLatch()
{
    // A held key's auto-repeat, due by now on the beam's clock (Keyboard.h).
    if (keyboard_.repeatArmed()) keyboard_.serviceRepeat(videoNow());
    // No CPU wired (a bare Memory in a test): no time passes, so there is
    // nothing to wait for.
    if (keyboard_.pasteHeld() && !cpu) keyboard_.releasePasteHold();
    if (keyboard_.pasteHeld()) {
        // Time is the crystal's (videoNow), not the CPU's cycles: under a 4x
        // accelerator 0.1 s is 4x the cycles, and the CPU-cycle count let a
        // line go after 25 ms (bug hunt 2026-10-31).
        const uint64_t now = videoNow();
        // The hash only when a sample is due: KEYIN reads $C000 every few
        // cycles, and hashing 1-2 KB on each read slowed the emulation ~3x
        // for as long as a line was held.
        auto textPageHash = [this] {
            uint64_t h = 1469598103934665603ull;      // FNV-1a over the text page
            for (uint32_t a = 0x0400; a < 0x0800; ++a) {
                h = (h ^ mem[a]) * 1099511628211ull;
                if (iieMode) h = (h ^ aux[a]) * 1099511628211ull;
            }
            return h;
        };
        // `now < lastSample`: the clock went BACK (a rewind, a session load —
        // the paste FIFO is deliberately not in a snapshot, so the hold
        // survives the jump). The unsigned differences below then wrap to a
        // huge figure and let the line go at once, unpaced — what the hold
        // exists to prevent. Start the watch again (bug hunt 2026-12-03).
        if (!pasteSettle_.tracking || now < pasteSettle_.lastSample) {
            pasteSettle_ = { true, now, now, now, textPageHash() };
        } else if (now - pasteSettle_.lastSample >= kSampleCycles) {
            pasteSettle_.lastSample = now;
            const uint64_t h = textPageHash();
            if (h != pasteSettle_.hash) { pasteSettle_.hash = h; pasteSettle_.stableSince = now; }
        }
        if (now - pasteSettle_.stableSince >= kSettleCycles
            || now - pasteSettle_.heldSince >= kMaxWaitCycles) {
            pasteSettle_.tracking = false;
            keyboard_.releasePasteHold();
        }
    } else {
        pasteSettle_.tracking = false;
    }
    return keyboard_.readLatch();
}
