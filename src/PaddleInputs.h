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

// PaddleInputs — the Apple II game-port state, split out of the Memory
// god-object (TODO P2, "one concern per file"). Four paddles ($C064-$C067),
// three push-buttons ($C061-$C063), and the Open/Solid-Apple + Shift modifier
// keys OR'd onto PB0/PB1/PB2. Memory owns one of these and forwards its
// $C061-$C067 reads and $C070 re-arm to it; the only piece Memory keeps is
// the master `cycleCounter`, which the paddle timer needs and which is
// passed in rather than duplicated here.
//
// Threading: the modifier keys are written from the GLFW key callback (the UI
// thread) and read by the CPU worker, so they are atomics — exactly as they
// were as bare Memory members. The paddle value/button arrays are written
// only under stateMutex (MainWindow's joystick block takes lockState()) and
// read by the worker while it holds the same lock, so they need no atomics;
// `input_io_smoke` and `ui_worker_contention` pin both facts.

#ifndef POM2_PADDLE_INPUTS_H
#define POM2_PADDLE_INPUTS_H

#include "HostIoEpoch.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace pom2 {

class PaddleInputs
{
public:
    // ── Writers ───────────────────────────────────────────────────────────
    // A CHANGE of what the host holds is an input the debugger's Step Back
    // cannot replay (HostIoEpoch.h): each setter reports it. Only a change —
    // these are called every frame with the same value — and, for Shift and
    // Control, only when a wiring carries them to the game port at all.
    void setPaddle(int idx, uint8_t value) {
        if (idx < 0 || idx >= 4) return;
        if (value_[idx] != value) pom2::noteHostIo();
        value_[idx] = value;
    }
    void setPaddleButton(int idx, bool down) {
        if (idx < 0 || idx >= 3) return;
        if (button_[idx] != down) pom2::noteHostIo();
        button_[idx] = down;
    }
    void setOpenAppleKey (bool down) { if (openApple_.exchange(down,  std::memory_order_relaxed) != down) pom2::noteHostIo(); }
    void setSolidAppleKey(bool down) { if (solidApple_.exchange(down, std::memory_order_relaxed) != down) pom2::noteHostIo(); }
    void setShiftKey     (bool down) {
        if (shift_.exchange(down, std::memory_order_relaxed) != down &&
            (shiftMod_.load(std::memory_order_relaxed) || iiWiring_.load(std::memory_order_relaxed) != 0))
            pom2::noteHostIo();
    }
    void setControlKey   (bool down) {
        if (ctrl_.exchange(down, std::memory_order_relaxed) != down &&
            iiWiring_.load(std::memory_order_relaxed) != 0)
            pom2::noteHostIo();
    }
    /// The //e "Shift key = SW2" modification: a wire from the Shift key to
    /// PB2. [B] Apple IIe Technical Reference (1985) p. 41 (page image): the
    /// "single-wire shift-key mod", "solder across the broken diamond
    /// labelled X6"; Apple IIe Technical Note #9 (Nov. 1988, text): X6 closed
    /// on boards 820-0087-C and later. Off by default, as in
    /// [D] MAME `apple2e.cpp` `kbd_shift_mod` L4104-4107 @ mame0289.
    void setShiftKeyMod  (bool on)   { shiftMod_.store(on,     std::memory_order_relaxed); }

    /// The ][ / ][+ modifications: Shift (and, for some word processors,
    /// Control) wired to a game-I/O input. [D] MAME `apple2.cpp` "Shift key
    /// mod" (a2_config 0x0c, L729-733 @ b2a182f0b7; mame0289 L712-716 has
    /// only the first two wirings): SW2 = Shift; PADDL2 = Shift + PADDL3 =
    /// Ctrl (Zardax, the "lewis" lowercase Monitor); SW0 = Shift + SW1 = Ctrl
    /// (Format-II, Sandy's Word Processor). Each wire is active LOW, as the
    /// //e one: `src/devices/bus/a2kbd/a2kbd.h:112,118` @ mame0289 "0 =
    /// pressed, 1 = not pressed". Separate from the //e
    /// setting, and read only on a ][ / ][+. Not fitted by default (a stock
    /// machine; MAME defaults to SW2).
    enum class IiShiftWiring : uint8_t { None = 0, Sw2 = 1, Paddl23 = 2, Sw01 = 3 };

    /// Is a joystick or a pair of paddles plugged into the game port? With
    /// nothing there each pot is an open circuit, so the 558 never times out
    /// and every paddle reads 255 ([B] Apple IIe Technical Note #6, Nov. 1988:
    /// "If after 4 ms the paddle output is not low, then there is a good chance
    /// that there is no paddle connected"); and on a ][ / ][+ the pull-downs of PB0
    /// and PB1 are in the controller, so those two inputs float HIGH and
    /// read pressed. [B] Sather, Understanding the Apple IIe p. 7-7 (page
    /// image): the //e has 470 ohm pull-downs on the KEYBOARD for PB0 and
    /// PB1, shared with the two Apple keys. No PB2 pull-down implied. [D] MAME
    /// `apple2.cpp` flags_r cases 1-2, L441-445 @ b2a182f0b7, "polls high if
    /// not connected, unlike IIe" — not in mame0289; `apple2e.cpp` case $C064
    /// L2162-2165 @ mame0289, `!is_device_connected()`.
    /// On a //c the two inputs rest at 3.2 V and 2.9 V, inside the "0" band
    /// ([B] IIc Technical Reference, © 1984, 1986, Fig. 11-42 p. 289), and the
    /// pots "may remain high indefinitely" (p. 200; page images). Default
    /// connected: a ][+ with nothing plugged in looks like a fire button
    /// held down to most games.
    void setConnected(bool on) { connected_.store(on, std::memory_order_relaxed); }
    bool connected() const     { return connected_.load(std::memory_order_relaxed); }
    /// A controller with a third button wired as Apple documents all three:
    /// a pull-down to ground, the switch to +5 V, so $C063 reads 0 at rest
    /// and 1 pressed. [B] Apple IIe Technical Reference (1985) p. 190 (page
    /// image): "connect each one to 560-ohm pull-down resistors connected to
    /// the ground and through single-pole, momentary-contact pushbutton
    /// switches to the +5 volt supply". Off by default: Apple's own paddles
    /// and two-button sticks leave PB2 floating (button2).
    void setThirdButton(bool on) { thirdButton_.store(on, std::memory_order_relaxed); }
    bool thirdButton() const     { return thirdButton_.load(std::memory_order_relaxed); }
    void setIiShiftWiring(IiShiftWiring w) { iiWiring_.store(uint8_t(w), std::memory_order_relaxed); }
    IiShiftWiring iiShiftWiring() const {
        return IiShiftWiring(iiWiring_.load(std::memory_order_relaxed));
    }

    // ── Push-button reads ($C061-$C063 bit 7) ─────────────────────────────
    // PB0/PB1 OR the paddle button with Open/Solid-Apple. PB2 is the game
    // port's third button — unless the //e Shift-key mod is fitted, and then
    // it is the Shift key ALONE and active LOW: the wire grounds PB2 while
    // Shift is held, so $C063 reads $80 with Shift UP. [B] Apple IIe Technical
    // Note #9: "when a shift key is depressed, SW2 is at ground potential".
    //
    // `iiPlus` = a ][ / ][+ (its own wirings); `iieMod` = a //e whose PB2
    // may carry the //e mod (not a //c). [D] MAME `apple2.cpp` flags_r cases
    // 1-3 and 6-7 (L441-466 @ b2a182f0b7).
    //
    // The Apple keys reach PB0/PB1 on a //e or //c only: a ][ / ][+ has no
    // Open- or Solid-Apple key ([B] Apple II Reference Manual 1979, the
    // keyboard; [D] MAME `apple2.cpp` flags_r L441-448 @ b2a182f0b7 reads sw0/sw1 or
    // the Shift/Ctrl mods, never an Apple key). Host Alt (Alt-Tab, a macOS
    // Option chord) pressed a ][+ game's fire buttons (bug hunt 2026-11-07).
    bool button0(bool iiPlus = false) const {
        if (iiPlus && iiShiftWiring() == IiShiftWiring::Sw01) return !shift_.load(std::memory_order_relaxed);
        const bool apple = !iiPlus && openApple_.load(std::memory_order_relaxed);
        if (!connected()) return iiPlus || apple;
        return button_[0] || apple;
    }
    bool button1(bool iiPlus = false) const {
        if (iiPlus && iiShiftWiring() == IiShiftWiring::Sw01) return !ctrl_.load(std::memory_order_relaxed);
        const bool apple = !iiPlus && solidApple_.load(std::memory_order_relaxed);
        if (!connected()) return iiPlus || apple;
        return button_[1] || apple;
    }
    bool button2(bool iieMod, bool iiPlus = false) const {
        if ((iieMod && shiftMod_.load(std::memory_order_relaxed))
            || (iiPlus && iiShiftWiring() == IiShiftWiring::Sw2))
            return !shift_.load(std::memory_order_relaxed);
        // Fitted: 0 at rest, 1 pressed (setThirdButton). A //c has no PB2.
        if ((iieMod || iiPlus) && connected() && thirdButton()) return button_[2];
        // PB2 is a TTL input with NOTHING pulling it down in an Apple or a
        // Kraft plug: [B] Sather, UtA IIe p. 7-7 ("The three pushbutton inputs ... are
        // actually TTL inputs") and Understanding the Apple II (1983) p. 7-9
        // (page image: "The two pull-down resistors in a paddle set are
        // installed in the plug" — two, for PB0 and PB1). [A] (by report) AppleWin GH#1234, users' machines: a bare ][+ reads
        // 1 1 1 1 on $C061-$C063, a //e enhanced 1 0 0 1, a Kraft joystick
        // leaves SW2 high; the SWITCHES photos (input_io_smoke_test.cpp) too. [D] MAME 14c441d5 and AppleWin Joystick.cpp:622-656 @ d3c98bae agree. POM2 read 0
        // here — the mame0287 rule, since corrected upstream — so a program
        // reading the Shift mod on SW2 saw Shift held for ever.
        // With no third button fitted a press still GROUNDS PB2, like the
        // Shift mod's wire: POM2's convention [F], kept because the host
        // input recordings made before `setThirdButton` were played on it.
        // `docs/audits/parite-apple2-2026-11-01.md`.
        return !(connected() && button_[2]);
    }
    /// PADDL2 / PADDL3 replaced by Shift / Ctrl (][+ only). -1 = the timer.
    int wiredPaddle(int idx, bool iiPlus) const {
        if (!iiPlus || iiShiftWiring() != IiShiftWiring::Paddl23 || idx < 2) return -1;
        return !(idx == 2 ? shift_ : ctrl_).load(std::memory_order_relaxed);
    }

    // ── The 558 timer, from Sather's formula ──────────────────────────────
    //
    // [B] `Understanding the Apple II` (1983) p. 7-11 (page image): the paddle knobs are on
    // 150 kOhm pots, each part of an R/C network feeding one output of a
    // quad timer, "designed so that the pulse width in microseconds will be
    // equal to (RP + 100) X .022 where RP is the resistance of a paddle.
    // Since the paddles are 150,000 ohm pots, the timer outputs can be
    // varied from 2 (100 X .022) to 3300 (150100 X .022) microseconds."
    //
    // Two constants come straight out of that sentence.
    //
    // `kCyclesPerCount` — what one unit of `value_` is worth. The monitor's
    // [C] PREAD at $FB25 in the II, II Plus and both IIe ROMs executes
    // LDA $C064,X / BPL / INY / BNE. Each continuing iteration costs
    // 4 + 2 + 2 + 3 = 11 cycles for X = 0..3; [B] Apple IIe Technical Note #6
    // calls it "a 11 usec. loop" (the firmware listing's 12 is wrong);
    // Sather, *Understanding the Apple II* p. 7-24 (page image), says the same. At
    // the machine's real composite 1.0205 MHz that is 10.78 us, which is MAME's 10 800 ns
    // (`apple2e.cpp:985` @ mame0289) to three figures. Sather's formula turns it into
    // a resistance: one count is 10.8/.022 = ~491 ohms of pot.
    //
    // `kFloorCycles` — the `+ 100` term, which POM2 and MAME both used to
    // drop. The network emits a ~2.2 us pulse even with the pot at zero, so
    // the shortest pulse is not zero-length. PREAD cannot see the difference
    // (its first sample is 10 cycles after the strobe, by which time a 2-cycle
    // pulse is long gone, so PDL(0) is still 0), but a guest timing the line
    // with its own tighter loop can.
    //
    // WHAT `value_` IS, AND WHAT IT IS NOT. It is the PREAD count of a
    // CORRECTLY ADJUSTED controller — which is what Apple's own setup
    // instructions produce, what every game assumes, and what MAME models
    // too. It is NOT a raw pot angle: mapping the axis onto the full
    // electrical sweep would move the stick centre from 128 counts to 154, a
    // regression for every program that centres on 128.
    //
    // 255 IS THE STOP, NOT A COUNT. PREAD saturates there (`INY` wraps,
    // `BNE` falls through, `DEY` leaves $FF), so 255 says "at least 255",
    // and a controller held against its stop runs to the end of the pot:
    // [B] Sather's 3300 us above, i.e. 3300/10.8 = ~306 counts.
    // [A] (by report) AppleWin GH#985 (tomcw, 2021-10-03), a real //e: an
    //     axis whose PREAD had timed out at 255 counted 70 more on the next
    //     one, not retriggered — a pulse of 325 counts or longer.
    // [D] AppleWin Joystick.cpp:768-770 @ d3c98bae, after KEGS: 287, tuned on
    //     one game (GH#1128: "286 worked for right, but not down").
    // A program with its own loop sees it: Learning with Leeper counts 33
    // cycles a pass and wants 96 passes (3168 cycles) for right and down, so
    // the 255 x 11 of before 2026-12-12 never moved its player either way.
    // [A] nick3092, Applefritter "IIe Joystick Issue" #1 and #16 (April
    //     2022). Two sticks with X pots of 114 and 118 kOhm topped out at
    //     244 and 233 on one //e, both 255 on a //c. Replacing C37 on the
    //     //e brought the two maxima to 255 and about 249 (order unspecified).
    // [F] The pulse beyond PREAD saturation. Time the 558 output at the
    //     stop of a given controller. A reading of 255 cannot prove 306.
    //
    // The RC network is still charging — bit 7 high — while fewer than
    // `armed_` STOCK cycles have elapsed since the trigger. The 558 is an
    // RC timer: real time, not CPU cycles — the caller converts
    // (Memory::stockCyclesBetween), or under a Zip with its paddle slow-down
    // off the paddles read 3-4x low. The count is the value AT the trigger,
    // as MAME stores an expiry time.
    // (The name is historical: the capacitor charges while this is true.)
    bool discharging(int idx, uint64_t stockElapsed) const {
        return !connected() || stockElapsed < armed_[idx];
    }

    /// One PREAD loop: 11 CPU cycles, ~10.78 us, ~491 ohms of pot.
    static constexpr uint32_t kCyclesPerCount = 11;
    /// Sather's `+ 100` ohms: ~2.2 us of pulse even at RP = 0.
    static constexpr uint32_t kFloorCycles    = 2;
    /// Where a 150 kOhm pot ends, in counts — 3300 us: what 255, the stop, is
    /// worth (see the note above).
    static constexpr uint32_t kStopCounts     = 306;
    /// The pulse an axis value is worth, in stock CPU cycles.
    static constexpr uint32_t pulseCycles(uint8_t value) {
        return (value == 255 ? kStopCounts : uint32_t{value}) * kCyclesPerCount + kFloorCycles;
    }

    // $C070 (mirrored $C070-$C07F). The 558 is four monostables, and a
    // running one cannot be retriggered: only an axis whose count has run out
    // restarts. [B] Apple IIe Technical Note #6: "retriggering (reading location
    // $C070) the 558 timer will not help ... The only way for the capacitor to
    // discharge is to let the circuit time out completely". [D] MAME
    // apple2e.cpp:2019-2035 @ mame0289, apple2.cpp controller_strobe_w: the same.
    // So PDL(1) read straight after PDL(0) still sees the first strobe's
    // count — the "add a delay between PDL reads" artifact of the hardware.
    //
    // Sather says the same in his own words, which is a stronger claim than
    // MAME parity — [B] `Understanding the Apple II` (1983), p. 7-24 (page image), on exactly
    // this Applesoft symptom: "the timer pulse may still be high from the
    // previous PREAD routine which read Timer 0, and the timers are not
    // retriggered by C07X if they have not yet reset from the previous
    // trigger." He also notes (p. 7-11) that the 558's RESET input "is not utilized
    // in the Apple" and that all four triggers are tied to the one $C07X line, which
    // is why POM2 re-arms all four axes here rather than the addressed one.

    // `stockSince(axis)`: stock cycles since that axis was triggered.
    // `videoNow`: the beam's clock at this one.
    template <class StockSince>
    void rearm(uint64_t cycleCounter, uint64_t videoNow, StockSince stockSince) {
        for (int i = 0; i < 4; ++i) {
            if (discharging(i, stockSince(i))) continue;
            latch_[i] = cycleCounter;
            strobeVideo_[i] = videoNow;
            armed_[i] = pulseCycles(value_[i]);
        }
    }

    // ── Snapshot ───────────────────────────────────────────────────────────
    uint64_t latchCycle(int idx = 0) const { return latch_[idx]; }
    uint32_t armedCount(int idx) const     { return armed_[idx]; }
    /// The beam's clock at each trigger; kNoStrobe = not known (power-on, an
    /// older snapshot).
    static constexpr uint64_t kNoStrobe = ~uint64_t(0);
    uint64_t strobeVideo(int idx) const    { return strobeVideo_[idx]; }
    void setStrobeVideo(int idx, uint64_t v) { strobeVideo_[idx] = v; }
    /// An older snapshot carries one latch: every axis triggered then, with
    /// the live values.
    void setLatchCycle(uint64_t c) {
        for (int i = 0; i < 4; ++i) {
            latch_[i] = c;
            strobeVideo_[i] = kNoStrobe;
            armed_[i] = pulseCycles(value_[i]);
        }
    }
    void setAxis(int idx, uint64_t latch, uint32_t armed) {
        latch_[idx] = latch;
        armed_[idx] = armed;
    }
    std::array<uint8_t, 6> sdkState() const
    {
        const auto flags = static_cast<uint8_t>((button_[0] ? 1 : 0) | (button_[1] ? 2 : 0) |
            (button_[2] ? 4 : 0) | (openApple_.load() ? 8 : 0) | (solidApple_.load() ? 16 : 0) |
            (shift_.load() ? 32 : 0) | (shiftMod_.load() ? 64 : 0) | (ctrl_.load() ? 128 : 0));
        return {value_[0], value_[1], value_[2], value_[3], flags,
                static_cast<uint8_t>(iiWiring_.load() | (thirdButton_.load() ? 64 : 0) |
                                     (connected_.load() ? 128 : 0))};
    }
    bool loadSdkState(const uint8_t* data, std::size_t size, bool apply)
    {
        if (!data || size != 6 || (data[5] & 0x3f) > static_cast<unsigned>(IiShiftWiring::Sw01))
            return false;
        if (!apply) return true;
        for (int i = 0; i < 4; ++i) value_[i] = data[i];
        for (int i = 0; i < 3; ++i) button_[i] = (data[4] & (1 << i)) != 0;
        // Stored, not set: a state being RESTORED is not an input arriving.
        openApple_.store((data[4] & 8) != 0,   std::memory_order_relaxed);
        solidApple_.store((data[4] & 16) != 0, std::memory_order_relaxed);
        shift_.store((data[4] & 32) != 0,      std::memory_order_relaxed);
        setShiftKeyMod((data[4] & 64) != 0);
        ctrl_.store((data[4] & 128) != 0,      std::memory_order_relaxed);
        setIiShiftWiring(static_cast<IiShiftWiring>(data[5] & 0x3f));
        setThirdButton((data[5] & 64) != 0);
        setConnected((data[5] & 128) != 0);
        return true;
    }

private:
    std::array<uint8_t, 4> value_ { 128, 128, 128, 128 };
    std::array<bool,    3> button_{ false, false, false };
    std::atomic<bool> openApple_ { false };
    std::atomic<bool> solidApple_{ false };
    std::atomic<bool> shift_     { false };
    std::atomic<bool> shiftMod_  { false };
    std::atomic<bool> ctrl_      { false };
    std::atomic<uint8_t> iiWiring_ { 0 };
    std::atomic<bool> connected_ { true };
    std::atomic<bool> thirdButton_ { false };
    // Boot-time value: cycleCounter - latch_ must exceed every paddle
    // threshold (max pulseCycles(255) = 3368) at power-on so an un-strobed $C064-$C067
    // reads low — else the //e "no paddle connected" self-test is confused.
    // `0 - (~0 - 0xFFFF)` = 0x10000 > 3368. (Copied verbatim from the old
    // Memory member's rationale.)
    std::array<uint64_t, 4> latch_{ ~uint64_t(0) - 0xFFFFu, ~uint64_t(0) - 0xFFFFu,
                                    ~uint64_t(0) - 0xFFFFu, ~uint64_t(0) - 0xFFFFu };
    std::array<uint32_t, 4> armed_{ 0, 0, 0, 0 };   // pulseCycles(value) at the trigger
    std::array<uint64_t, 4> strobeVideo_{ kNoStrobe, kNoStrobe, kNoStrobe, kNoStrobe };
};

} // namespace pom2

#endif // POM2_PADDLE_INPUTS_H
