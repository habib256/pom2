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

// Input I/O smoke test — pins the observable bus behaviour of the keyboard,
// the paddles and the push-buttons THROUGH memRead/memWrite, deliberately
// without reaching into Memory's internals.
//
// This is the safety net the Memory god-object split (TODO P2: extract
// Keyboard + PaddleInputs) has to pass unchanged. The split moves this state
// out of Memory into its own classes; if the extraction is behaviour-
// preserving, every assertion here still holds against the same
// memRead/memWrite calls a 6502 driver makes. Written BEFORE the split, on
// purpose — a net woven after the fall catches nothing.
//
// References for the numbers, all already cited in Memory.cpp:
//   * $C000 keyboard latch: low 7 = key, bit 7 = strobe/ready.
//   * $C010 clears the strobe and drains one queued byte.
//   * $C061-$C063 push-buttons / Open-Apple / Solid-Apple in bit 7.
//   * $C064-$C067 paddle RC discharge: bit 7 high while
//     `cycleCounter - paddleLatchCycle < paddleValue * 11`.
//   * $C070 (mirrored $C070-$C07F) re-arms the paddle timer.

#include "M6502.h"
#include "Memory.h"
#include "PaddleMouse.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <utility>
#include <vector>

namespace {

constexpr uint16_t kKbd    = 0xC000;
constexpr uint16_t kStrobe = 0xC010;
constexpr uint16_t kBtn0   = 0xC061;
constexpr uint16_t kBtn1   = 0xC062;
constexpr uint16_t kBtn2   = 0xC063;
constexpr uint16_t kPdl0   = 0xC064;
constexpr uint16_t kPdlRst = 0xC070;

bool ready(Memory& mem)     { return (mem.memRead(kKbd) & 0x80) != 0; }
uint8_t keyByte(Memory& mem){ return mem.memRead(kKbd) & 0x7F; }

// ── 1. The keyboard latch: queue, read, strobe-clear ──────────────────────
void testKeyboardLatch()
{
    Memory mem;

    // Nothing queued: strobe low, and clearing it is harmless.
    assert(!ready(mem));
    (void)mem.memRead(kStrobe);
    assert(!ready(mem));

    // One key: strobe high, low 7 bits carry it, and the byte STAYS latched
    // across repeated $C000 reads (the strobe is level, not a one-shot read).
    mem.queueKey('A');
    assert(ready(mem));
    assert(keyByte(mem) == 'A');
    assert(keyByte(mem) == 'A' && "reading $C000 must not consume the key");
    assert(ready(mem)   && "reading $C000 must not clear the strobe");

    // $C010 clears the strobe while the character remains readable.
    (void)mem.memRead(kStrobe);
    assert(!ready(mem) && "a $C010 access must drop the strobe");
    assert(keyByte(mem) == 'A');

    // A live keystroke is NEWEST-WINS, not FIFO: two queueKey calls with no
    // paste in flight behave like the hardware latch — the second overwrites
    // the first unread byte, exactly as fast typing does on real silicon.
    mem.queueKey('X');
    mem.queueKey('Y');
    assert(ready(mem) && keyByte(mem) == 'Y' &&
           "queueKey with no paste in flight must be newest-wins");
    (void)mem.memRead(kStrobe);
    assert(!ready(mem) && "no queue behind a live key — the strobe stays clear");

    // A host PASTE, by contrast, is a FIFO drained one byte per strobe clear.
    const char burst[] = "AB";
    const size_t n = mem.pasteRawKeys(burst, 2);
    assert(n == 2);
    assert(ready(mem) && keyByte(mem) == 'A');
    (void)mem.memRead(kStrobe);
    assert(ready(mem) && keyByte(mem) == 'B' &&
           "the paste FIFO must promote the next byte on the strobe clear");
    (void)mem.memRead(kStrobe);
    assert(!ready(mem));

    std::printf("[ OK ] keyboard latch: newest-wins key, FIFO paste, strobe-drain\n");
}

// ── 2. Push-buttons and the Apple modifier keys ───────────────────────────
void testButtons()
{
    Memory mem;

    // PB0/PB1 up: bit 7 low (the plug's pull-downs). PB2 has no pull-down in
    // any Apple plug and floats HIGH — [A] GH#1234 measured, [B] Sather 7-9.
    assert((mem.memRead(kBtn0) & 0x80) == 0);
    assert((mem.memRead(kBtn1) & 0x80) == 0);
    assert((mem.memRead(kBtn2) & 0x80) != 0 && "PB2 floats high at rest");

    // Paddle buttons 0..2 raise bit 7 of $C061..$C063 respectively.
    mem.setPaddleButton(0, true);
    assert((mem.memRead(kBtn0) & 0x80) != 0);
    assert((mem.memRead(kBtn1) & 0x80) == 0 && "button 0 must not bleed to $C062");
    mem.setPaddleButton(0, false);
    assert((mem.memRead(kBtn0) & 0x80) == 0);

    // A ][ / ][+ (this Memory's default) has no Apple keys: host Alt must not
    // press its fire buttons (bug hunt 2026-11-07).
    mem.setOpenAppleKey(true);
    mem.setSolidAppleKey(true);
    assert((mem.memRead(kBtn0) & 0x80) == 0 && "no Open-Apple on a ][+");
    assert((mem.memRead(kBtn1) & 0x80) == 0 && "no Solid-Apple on a ][+");
    mem.setOpenAppleKey(false);
    mem.setSolidAppleKey(false);

    // On a //e, Open-Apple is wired to PB0 ($C061), Solid-Apple to PB1
    // ($C062) — OR'd with the paddle buttons on the same wire.
    mem.setIIEMode(true);
    mem.setOpenAppleKey(true);
    assert((mem.memRead(kBtn0) & 0x80) != 0);
    assert((mem.memRead(kBtn1) & 0x80) == 0);
    mem.setOpenAppleKey(false);
    mem.setSolidAppleKey(true);
    assert((mem.memRead(kBtn1) & 0x80) != 0);
    assert((mem.memRead(kBtn0) & 0x80) == 0);
    mem.setSolidAppleKey(false);
    assert((mem.memRead(kBtn1) & 0x80) == 0);

    std::printf("[ OK ] push-buttons + Open/Solid-Apple on PB0/PB1\n");
}

// ── 2b. The //e Shift-key mod on PB2 (INPUT-001) ──────────────────────────
// MAME `apple2e.cpp` c000_r $C063: with `kbd_shift_mod` the bit is the
// Shift key, active LOW (the wire grounds PB2 while Shift is held), and the
// game port's button 2 is out of the circuit. Without the mod, Shift is not
// on $C063 at all. The old dead code OR'd Shift in HIGH.
void testShiftKeyMod()
{
    Memory mem;
    mem.setIIEMode(true);
    mem.setShiftKey(true);
    // Without the mod Shift is not on PB2 — and PB2 floats HIGH on its own
    // ([A] GH#1234, [B] Sather 7-4/7-9), so it reads $80 with Shift held too.
    assert((mem.memRead(kBtn2) & 0x80) != 0 && "no mod: Shift is not on PB2, which floats high");
    mem.setShiftKey(false);

    mem.setShiftKeyMod(true);
    assert((mem.memRead(kBtn2) & 0x80) != 0 && "mod: Shift UP reads $80");
    mem.setShiftKey(true);
    assert((mem.memRead(kBtn2) & 0x80) == 0 && "mod: Shift DOWN grounds PB2");
    mem.setShiftKey(false);
    mem.setPaddleButton(2, true);
    assert((mem.memRead(kBtn2) & 0x80) != 0 && "mod: button 2 is cut off, Shift up");
    mem.setPaddleButton(2, false);

    // A ][+ has no such option here (MAME wires it through another switch).
    mem.setIIEMode(false);
    assert((mem.memRead(kBtn2) & 0x80) != 0 && "][+: PB2 is the game port's — and floats high, nothing pulls it down");
    std::printf("[ OK ] //e Shift-key mod: Shift on PB2, active low\n");
}

// ── 2b'. The ][ / ][+ Shift-key mods: MAME apple2.cpp's three wirings ─────
// c060_r cases 1-3 and 6-7: SW2 = Shift; PADDL2 = Shift + PADDL3 = Ctrl;
// SW0 = Shift + SW1 = Ctrl. Every wire active LOW (a2kbd.h "0 = pressed"),
// read only on a ][ / ][+ — the //e keeps its own setting.
void testIiShiftWirings()
{
    using W = pom2::PaddleInputs::IiShiftWiring;
    Memory mem;                                         // ][+ mode
    auto up = [&](uint16_t a) { return (mem.memRead(a) & 0x80) != 0; };

    mem.setShiftKey(true);
    assert(up(kBtn2) && "not fitted: Shift is nowhere — PB2 just floats high, Shift or not");
    mem.setShiftKey(false);

    mem.setIiShiftWiring(W::Sw2);
    assert(up(kBtn2));
    mem.setShiftKey(true);
    assert(!up(kBtn2) && "SW2: Shift down grounds PB2");
    mem.setShiftKey(false);

    mem.setIiShiftWiring(W::Paddl23);
    assert(up(0xC066) && up(0xC067) && "PADDL2/3: both keys up read $80");
    mem.setShiftKey(true);
    assert(!up(0xC066) && up(0xC067));
    mem.setShiftKey(false);
    mem.setControlKey(true);
    assert(up(0xC066) && !up(0xC067));
    mem.setControlKey(false);

    mem.setIiShiftWiring(W::Sw01);
    assert(up(kBtn0) && up(kBtn1));
    mem.setShiftKey(true);
    assert(!up(kBtn0) && up(kBtn1));
    mem.setShiftKey(false);
    mem.setControlKey(true);
    assert(up(kBtn0) && !up(kBtn1));
    mem.setControlKey(false);

    // A //e ignores every ][+ wiring: its PB0/PB1 are the Apple keys.
    mem.setIIEMode(true);
    assert(!up(kBtn0) && !up(kBtn1));
    std::printf("[ OK ] ][+ Shift-key mods: SW2, PADDL2/3, SW0/1, active low\n");
}

// ── 2b''. Nothing on the game port ─────────────────────────────────────
// MAME apple2.cpp c060_r: a ][+'s PB0/PB1 "poll high if not connected,
// unlike IIe" (their pull-downs are in the controller), and on both machines
// an empty port's paddles never time out (`!is_device_connected()`). The
// setting defaults to connected, so nothing changes until it is turned off.
void testEmptyGamePort()
{
    auto up = [](Memory& m, uint16_t a) { return (m.memRead(a) & 0x80) != 0; };
    Memory plus;                                        // ][+
    assert(!up(plus, kBtn0) && !up(plus, kBtn1) && "connected by default: released");
    plus.setGamePortConnected(false);
    assert(up(plus, kBtn0) && up(plus, kBtn1) && "][+ empty port: PB0/PB1 float high");
    assert(up(plus, kBtn2) && "PB2 floats high: no pull-down in any plug (GH#1234: ][+ bare = 1 1 1 1)");
    plus.memRead(kPdlRst);
    for (int i = 0; i < 20000; ++i) plus.memRead(0xC000);   // far past any count
    assert(up(plus, kPdl0) && up(plus, 0xC067) && "empty port: paddles never time out");
    plus.setPaddleButton(0, false);
    plus.setGamePortConnected(true);
    assert(!up(plus, kBtn0));

    Memory iie;
    iie.setIIEMode(true);
    iie.setGamePortConnected(false);
    assert(!up(iie, kBtn0) && !up(iie, kBtn1) && "//e: pull-downs on the board");
    iie.setOpenAppleKey(true);
    assert(up(iie, kBtn0) && "the Apple keys still work");
    iie.setOpenAppleKey(false);
    assert(up(iie, kPdl0) && "//e empty port: paddle reads 255");
    std::printf("[ OK ] empty game port: ][+ PB0/PB1 high, paddles 255\n");
}

// ── 2b'''. A third button, wired as Apple documents it ───────────────────
// [B] IIe Technical Reference (1985) p. 190: pull-down to ground, switch to
// +5 V, so 0 at rest and 1 pressed. The Shift mods and the Joyport win.
void testThirdButton()
{
    using W = pom2::PaddleInputs::IiShiftWiring;
    for (const bool iie : {false, true}) {
        Memory mem;
        mem.setIIEMode(iie);
        auto up = [&] { return (mem.memRead(kBtn2) & 0x80) != 0; };
        assert(up() && "none fitted: PB2 floats high");
        // An unfitted press grounds PB2: older recordings play on it.
        mem.setPaddleButton(2, true);
        assert(!up());
        mem.setPaddleButton(2, false);
        const auto before = mem.sdkPaddleState();
        assert((before[5] & 64) == 0 && "the default state's bytes are unchanged");

        mem.setGamePortThirdButton(true);
        assert(!up() && "fitted: 0 at rest");
        mem.setPaddleButton(2, true);
        assert(up() && "fitted: 1 pressed");
        const auto fitted = mem.sdkPaddleState();

        // Unplugged with its controller; back with it.
        mem.setGamePortConnected(false);
        assert(up());
        mem.setGamePortConnected(true);

        // The Shift mod takes the wire: active low, the button cut off.
        if (iie) mem.setShiftKeyMod(true); else mem.setIiShiftWiring(W::Sw2);
        mem.setPaddleButton(2, false);
        assert(up());
        mem.setShiftKey(true);
        assert(!up());
        mem.setShiftKey(false);
        if (iie) mem.setShiftKeyMod(false); else mem.setIiShiftWiring(W::None);

        // The Joyport answers for itself, fitted or not.
        for (const uint8_t contacts : {uint8_t(0), uint8_t(pom2::SiriusJoyport::Rightward)}) {
            mem.setJoyportMode(pom2::SiriusJoyport::Left);
            mem.setJoyportContacts(0, contacts);
            const bool with = up();
            mem.setGamePortThirdButton(false);
            assert(up() == with);
            mem.setGamePortThirdButton(true);
        }
        mem.setJoyportMode(pom2::SiriusJoyport::Off);

        // The state a session, a rewind or a recording carries.
        Memory back;
        back.setIIEMode(iie);
        assert(back.loadSdkPaddles(fitted.data(), fitted.size(), true));
        assert((back.memRead(kBtn2) & 0x80) != 0 && back.sdkPaddleState() == fitted);
        assert(back.loadSdkPaddles(before.data(), before.size(), true));
        assert((back.memRead(kBtn2) & 0x80) != 0 && back.sdkPaddleState() == before);
    }
    std::printf("[ OK ] third button: 0 at rest and 1 pressed when fitted, high with none\n");
}

// ── 2b''''. Every address $C000-$C08F, as real machines read it ──────────
// [A] (by report) arekkusu42's SWITCHES (2025): the hi-res page filled with
// $00, then $FF, HIRES/FULL/PAGE1/GRAPHICS set before each read, so a bit that
// follows the fill floats.
//   * //e: photo of a real enhanced //e, "October 2025", MAME PR #14307. The
//     author ran MAME with `-gameio ""` to match it: NOTHING on the game port.
//     The cassette jack is not mentioned. The last key was '8' ($38).
//   * ][+: photo of a CLONE ("COSMO ]["), not an Apple; applefritter "Help
//     wanted testing softswitches", posts 2 and 4, 2025-10-12. Its game port
//     is not described and reads like a two-paddle plug (PB0/PB1 and PADDL0/1
//     low), so $C06X is left out here. The last key was RETURN ($0D).
void testSoftSwitchScan()
{
    for (const bool iie : {true, false}) {
        const uint8_t key = iie ? 0x38 : 0x0D;
        for (const uint8_t fill : {uint8_t(0x00), uint8_t(0xFF)}) {
            Memory mem;
            mem.setIIEMode(iie);
            mem.setGamePortConnected(false);
            mem.queueKey(static_cast<char>(key));
            (void)mem.memRead(kStrobe);
            for (int a = 0x2000; a < 0x4000; ++a) mem.memWrite(static_cast<uint16_t>(a), fill);
            for (int low = 0; low < 0x90; ++low) {
                if (!iie && (low & 0xF0) == 0x60) continue;
                for (uint16_t a : {0xC057, 0xC052, 0xC054, 0xC050}) (void)mem.memRead(a);
                const uint8_t got = mem.memRead(static_cast<uint16_t>(0xC000 + low));
                if (low >= 0x80) { (void)mem.memRead(0xC081); (void)mem.memRead(0xC081); }

                uint8_t want = fill;                                   // floats
                if (low < 0x10) want = key;
                else if (iie && low < 0x20)                            // BANK2, VBL', HIRES on
                    want = key | ((low == 0x11 || low == 0x19 || low == 0x1D) ? 0x80 : 0x00);
                else if ((low & 0xF0) == 0x60) {                       // D7 driven, D0-D6 float
                    const int input = low & 7;                         // PB0, PB1 pulled down
                    want = (fill & 0x7F) | ((input == 1 || input == 2) ? 0x00 : 0x80);
                }
                if (got != want) {
                    std::printf("%s $C0%02X fill $%02X: read $%02X, the photo shows $%02X\n",
                                iie ? "//e" : "][+", low, fill, got, want);
                    assert(false && "soft-switch scan differs from the real machine");
                }
            }
        }
    }
    std::printf("[ OK ] $C000-$C08F read as the enhanced //e and the ][+ clone photographed\n");
}

// ── 2c. The host mouse as paddles (INPUT-003, PaddleMouse.h) ──────────────
void testPaddleMouse()
{
    using pom2::paddlemouse::axisToPaddle;
    // Edge to edge over a 100..500 px screen.
    assert(axisToPaddle(100, 100, 500, 1.0) == 0);
    assert(axisToPaddle(300, 100, 500, 1.0) == 128);
    assert(axisToPaddle(500, 100, 500, 1.0) == 255);
    // The edges are the knob's stops: off-screen holds, never wraps.
    assert(axisToPaddle(-50, 100, 500, 1.0) == 0);
    assert(axisToPaddle(900, 100, 500, 1.0) == 255);
    // Range 0.5: the middle half sweeps it all, twice as fast.
    assert(axisToPaddle(200, 100, 500, 0.5) == 0);
    assert(axisToPaddle(400, 100, 500, 0.5) == 255);
    assert(axisToPaddle(250, 100, 500, 0.5) == 64);
    // A range below the floor is clamped; a degenerate screen is centred.
    assert(axisToPaddle(300, 100, 500, 0.0) == 128);
    assert(axisToPaddle(300, 100, 100, 1.0) == 128);
    assert(axisToPaddle(std::numeric_limits<double>::quiet_NaN(), 100, 500, 1.0) == 128);
    assert(axisToPaddle(500, 100, std::numeric_limits<double>::infinity(), 1.0) == 128);
    assert(axisToPaddle(200, 100, 500, std::numeric_limits<double>::quiet_NaN()) == 64);
    std::printf("[ OK ] mouse → paddles: absolute, clamped at the screen edges\n");
}

// ── 3. Paddle RC discharge timing and the $C070 re-arm ────────────────────
void testPaddleTiming()
{
    Memory mem;

    // Re-arm the timer at the current cycle, then set a mid value.
    mem.setPaddle(0, 100);
    (void)mem.memRead(kPdlRst);          // paddleLatchCycle = now

    // Immediately after the reset, bit 7 is high (timer still charging).
    assert((mem.memRead(kPdl0) & 0x80) != 0 &&
           "a freshly reset paddle must read high");

    // Just before the threshold (100 * 11 = 1100 cycles) it stays high…
    mem.advanceCycles(1000);
    assert((mem.memRead(kPdl0) & 0x80) != 0);

    // …and past it, bit 7 falls.
    mem.advanceCycles(200);              // now 1200 > 1100
    assert((mem.memRead(kPdl0) & 0x80) == 0 &&
           "the paddle must discharge once elapsed exceeds value * 11");

    // $C070 re-arms it: high again from the new latch point.
    (void)mem.memRead(kPdlRst);
    assert((mem.memRead(kPdl0) & 0x80) != 0 &&
           "$C070 must restart the discharge timer");

    // A larger value discharges later — the reading is monotone in value.
    // (Let the running count expire first: see the lockout below.)
    mem.advanceCycles(1200);
    mem.setPaddle(0, 255);
    (void)mem.memRead(kPdlRst);
    mem.advanceCycles(1200);             // past a 100-paddle, not a 255 one
    assert((mem.memRead(kPdl0) & 0x80) != 0 &&
           "a 255 paddle must still read high at 1200 cycles");

    std::printf("[ OK ] paddle RC discharge timing + $C070 re-arm\n");
}

// ── 3b. Sather's `(RP + 100) x .022`: the pulse has a FLOOR ──────────────
//
// `Understanding the Apple II` (1983) ch. 7: the knobs are 150 kOhm pots in
// an R/C network "designed so that the pulse width in microseconds will be
// equal to (RP + 100) X .022 where RP is the resistance of a paddle. Since
// the paddles are 150,000 ohm pots, the timer outputs can be varied from
// 2 (100 X .022) to 3300 (150100 X .022) microseconds."
//
// POM2 (and MAME, `apple2e.cpp:1007`, 10 800 ns a count with no offset)
// dropped the `+ 100` term, so a paddle at 0 emitted a ZERO-length pulse.
// The real network still gives ~2.2 us — about two cycles — with the pot at
// its stop. PREAD cannot tell the difference (its first sample is 10 cycles
// after the strobe), which is why this went unnoticed and why the fix must
// not move PDL(n): both halves are asserted here.
void testPaddlePulseFloor()
{
    Memory mem;

    // A paddle at 0 is high for ~2 cycles, not 0.
    mem.setPaddle(0, 0);
    (void)mem.memRead(kPdlRst);
    assert((mem.memRead(kPdl0) & 0x80) != 0 &&
           "a paddle at its stop still emits Sather's ~2.2 us pulse");
    mem.advanceCycles(1);
    assert((mem.memRead(kPdl0) & 0x80) != 0 && "the floor is 2 cycles, not 1");
    mem.advanceCycles(1);                       // now 2 cycles elapsed
    assert((mem.memRead(kPdl0) & 0x80) == 0 &&
           "the floor pulse must end after ~2 cycles");

    // ...and PDL(n) still returns n. PREAD samples 10 cycles after the
    // strobe and every 11 after that; the floor must not push a boundary
    // value up a count. Walked here the way PREAD walks it.
    for (uint8_t v : { uint8_t(0), uint8_t(1), uint8_t(2), uint8_t(127),
                       uint8_t(128), uint8_t(254), uint8_t(255) }) {
        Memory m;
        m.setPaddle(0, v);
        (void)m.memRead(kPdlRst);
        m.advanceCycles(10);                    // PREAD's LDY/NOP/NOP/LDA
        int count = 0;
        // [C] PREAD ($FB25): INY wraps at 256, BNE falls through, DEY leaves
        // $FF — the count stops at 255 however long the pulse still is.
        while (count < 255 && (m.memRead(kPdl0) & 0x80) != 0) {
            ++count;
            m.advanceCycles(11);                // one PREAD loop
        }
        if (count != static_cast<int>(v)) {
            std::printf("FAIL: PREAD on a paddle of %u returned %d\n",
                        static_cast<unsigned>(v), count);
            std::abort();
        }
    }
    std::printf("[ OK ] paddle pulse floor (Sather's +100 ohms), PDL(n) == n\n");
}

// ── 4. The 558 one-shots are not retriggered while they run ──────────────
// MAME apple2e.cpp:2053-2056: each axis reloads on $C070 only if its count
// has run out. PDL(0) then PDL(1) at once: the second strobe lands while
// paddle 1 is still counting from the first, so paddle 1 times out against
// the FIRST strobe — the hardware's "PDL(1) after PDL(0) reads low".
void testPaddleNoRetrigger()
{
    Memory mem;
    mem.advanceCycles(5000);
    mem.setPaddle(0, 10);                // 110 cycles
    mem.setPaddle(1, 200);               // 2200 cycles
    (void)mem.memRead(kPdlRst);          // both triggered at T
    mem.advanceCycles(150);              // paddle 0 done, paddle 1 running
    (void)mem.memRead(kPdlRst);          // re-triggers paddle 0 only
    assert((mem.memRead(kPdl0) & 0x80) != 0 &&
           "an expired axis restarts on the strobe");
    mem.advanceCycles(2200 - 150 + 10);  // T + 2210
    assert((mem.memRead(kPdl0 + 1) & 0x80) == 0 &&
           "paddle 1 times out against the first strobe, not the second");

    // A snapshot round-trip carries every axis's timer.
    mem.setPaddle(2, 255);
    (void)mem.memRead(kPdlRst);          // all four expired: all restart
    mem.advanceCycles(100);
    (void)mem.memRead(kPdlRst);          // a no-op: everything still runs
    std::vector<uint8_t> blob;
    mem.appendSnapshotState(blob);
    Memory back;
    back.setPaddle(2, 0);
    back.setCycleCounter(mem.getCycleCounter());
    assert(back.loadSnapshotState(blob.data(), blob.size()));
    back.advanceCycles(3260);            // 3360 after the restart, of 3368
    assert((back.memRead(kPdl0 + 2) & 0x80) != 0 &&
           "the armed count (255) travels with the snapshot");
    back.advanceCycles(100);
    assert((back.memRead(kPdl0 + 2) & 0x80) == 0);
    std::printf("[ OK ] 558 one-shots are not retriggered while counting\n");
}

}  // namespace

// ── 5. A stick at its stop outlasts PREAD's 255 ───────────────────────────
// PREAD saturates at 255, so a program with a longer loop of its own is what
// sees where the pot ends (Sather: 3300 us). This one counts both axes, 33
// cycles a pass, as Learning with Leeper does: right and down need 96 passes
// (AppleWin GH#1128). It read 85 until 2026-12-12.
void testPaddleStop()
{
    static constexpr uint8_t kLoop[] = {
        0xA2, 0x00,             // 0300 LDX #0
        0x8E, 0x00, 0x04,       // 0302 STX $0400
        0x8E, 0x01, 0x04,       // 0305 STX $0401
        0x8E, 0x70, 0xC0,       // 0308 STX $C070
        0xAD, 0x64, 0xC0,       // 030B LDA $C064
        0x30, 0x04,             // 030E BMI $0314
        0xEA, 0xEA, 0x10, 0x03, // 0310 NOP NOP BPL $0317
        0xEE, 0x00, 0x04,       // 0314 INC $0400
        0xAD, 0x65, 0xC0,       // 0317 LDA $C065
        0x30, 0x04,             // 031A BMI $0320
        0xEA, 0xEA, 0x10, 0x03, // 031C NOP NOP BPL $0323
        0xEE, 0x01, 0x04,       // 0320 INC $0401
        0xEA, 0xCA,             // 0323 NOP DEX
        0xD0, 0xE4,             // 0325 BNE $030B
        0x4C, 0x27, 0x03,       // 0327 JMP $0327
    };
    auto passes = [](uint8_t x, uint8_t y) {
        Memory mem;
        M6502 cpu(&mem);
        mem.setCpu(&cpu);
        for (size_t i = 0; i < sizeof kLoop; ++i)
            mem.memWrite(static_cast<uint16_t>(0x0300 + i), kLoop[i]);
        mem.setPaddle(0, x);
        mem.setPaddle(1, y);
        cpu.setProgramCounter(0x0300);
        cpu.run(20000);
        assert(cpu.getProgramCounter() == 0x0327 && "the loop never ended");
        return std::pair<int, int>{ mem.memRead(0x0400), mem.memRead(0x0401) };
    };
    const auto stop = passes(255, 255);
    assert(stop.first >= 96 && stop.second >= 96 && "a stick at its stop is cut short");
    const auto mixed = passes(255, 0);
    assert(mixed.first >= 96 && mixed.second <= 1 && "one axis's stop moved the other");
    // Everything short of the stop keeps its 11 cycles a count.
    const auto centre = passes(128, 128);
    assert(centre.first >= 42 && centre.first <= 44);
    const auto below = passes(254, 254);
    assert(below.first >= 84 && below.first <= 86);
    std::printf("[ OK ] a stick at its stop runs to the end of its pot (%d passes)\n", stop.first);
}

// The pulse runs from the bus access of the strobe, whatever its instruction: read
// N cycles after it, value 2 (24 cycles) is high up to N = 23 each time.
void testPaddlePulseStart()
{
    static constexpr uint8_t kStrobes[][3] = {
        { 0x8D, 0x70, 0xC0 },   // STA $C070
        { 0x9D, 0x70, 0xC0 },   // STA $C070,X
        { 0xB1, 0x20, 0xEA },   // LDA ($20),Y
        { 0x91, 0x20, 0xEA },   // STA ($20),Y
    };
    static constexpr int kGap[] = { 0, 0, 2, 2 };         // the NOP after the short ones
    // An indexed store reads $C070 on the cycle before it writes, and that read starts
    // the pulse; the 65C02's (zp),Y one reads its pointer again instead.
    static constexpr int kLast[2][4] = { { 23, 22, 23, 22 }, { 23, 22, 23, 23 } };
    for (int i = 0; i < 8; ++i) {
        const int k = i & 3, cmos = i >> 2;
        int last = -1;
        for (int nops = 0; nops < 16; ++nops)
            for (int odd = 0; odd < 2; ++odd) {
                Memory mem;
                M6502 cpu(&mem);
                mem.setCpu(&cpu);
                cpu.setCpuMode(cmos ? M6502::CpuMode::CMOS : M6502::CpuMode::NMOS);
                mem.memWrite(0x20, 0x70);
                mem.memWrite(0x21, 0xC0);
                uint16_t at = 0x0300;
                for (const uint8_t b : { 0xA2, 0x00, 0xA0, 0x00 }) mem.memWrite(at++, uint8_t(b));
                for (const uint8_t b : kStrobes[k]) mem.memWrite(at++, b);
                if (odd) { mem.memWrite(at++, 0xA5); mem.memWrite(at++, 0x00); }      // LDA $00: 3 cycles
                for (int n = 0; n < nops; ++n) mem.memWrite(at++, 0xEA);
                for (const uint8_t b : { 0xAD, 0x64, 0xC0 }) mem.memWrite(at++, uint8_t(b));
                mem.setPaddle(0, 2);
                mem.advanceCycles(5000);
                cpu.setProgramCounter(0x0300);
                while (cpu.getProgramCounter() != at) cpu.step();
                const int gap = 4 + kGap[k] + 3 * odd + 2 * nops;   // access to access
                if (cpu.getAccumulator() & 0x80) last = std::max(last, gap);
            }
        if (last != kLast[cmos][k]) std::printf("strobe %d: last charged read %d cycles after it\n", k, last);
        assert(last == kLast[cmos][k] && "the pulse starts at $C070's bus access");
    }
    std::printf("[ OK ] a paddle pulse runs from the bus access of its strobe\n");
}

int main()
{
    testKeyboardLatch();
    testPaddlePulseStart();
    testButtons();
    testShiftKeyMod();
    testIiShiftWirings();
    testEmptyGamePort();
    testThirdButton();
    testSoftSwitchScan();
    testPaddleMouse();
    testPaddleTiming();
    testPaddlePulseFloor();
    testPaddleNoRetrigger();
    testPaddleStop();
    std::printf("input_io_smoke_test: OK\n");
    return 0;
}
