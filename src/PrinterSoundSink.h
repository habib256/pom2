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

// PrinterSoundSink — header-only abstract interface so `ImageWriter` can
// report mechanical events without dragging the miniaudio-based
// `PrinterSoundDevice` translation unit into every headless build and test.
// Same pattern, and the same reason, as `FloppySoundSink`.
//
// ── Why there is no `emuCycles` here, unlike the floppy ───────────────────
//
// `FloppySoundSink::step` carries an emulated-cycle stamp because the GUEST
// drives the stepper directly: under POM2's ~60x disk turbo a whole phase
// sweep lands inside one audio buffer, so wall-clock gaps collapse to zero and
// the cadence classifier goes deaf.
//
// The printer's events come from its mechanism, which runs on the MACHINE's
// time since 2026-11-30 (`ImageWriter::advance`, driven by PrinterMechanism
// from the CPU's slices, at the head's 250 cps draft / 45 cps NLQ): k times
// faster under the speed menu's xk, slower in slow motion, not at all while
// the machine is paused, unchanged by an accelerator. They are emitted as the
// mechanism reaches them — a slice (~4 ms of machine time) at a time — and
// the device spaces its grains along the audio timeline, scaled by the
// pacing k it is handed (`setHostPacing`): what one hears at x2 is the x1
// printer played twice as fast, pitch included. (Until 2026-11-30 the
// mechanism ran on the host's clock on purpose, at 250 cps whatever the
// machine did.)

#ifndef POM2_PRINTER_SOUND_SINK_H
#define POM2_PRINTER_SOUND_SINK_H

class PrinterSoundSink
{
public:
    virtual ~PrinterSoundSink() = default;

    /// The head fired a column of pins. `pins` is how many wires struck
    /// (1-9), which is what makes a dense graphic louder than a full stop.
    /// Called once per printed character and once per bit-image column, so
    /// at speed this arrives in the low thousands per second — the consumer
    /// is expected to turn a RATE into a buzz rather than trigger a click
    /// per call.
    virtual void strike(int pins) = 0;

    /// The carriage swept back to the left margin. `inches` is how far it
    /// travelled, which sets how long the sweep is heard for.
    virtual void carriageReturn(double inches) = 0;

    /// The platen advanced (or reversed) by `inches`. Sign is ignored by the
    /// sound — a reverse feed makes the same noise.
    virtual void paperFeed(double inches) = 0;

    /// Power switched on or off, for the relay/idle hum.
    virtual void power(bool on) = 0;

    /// The print quality the head is working in changed: 0 correspondence
    /// (the ImageWriter's "standard"), 1 draft, 2 near letter quality. The
    /// three do not sound alike — the head makes one, two or more passes at
    /// different speeds — and a recorded bank has a take for each. Default:
    /// ignored, which is what a synthesiser with one head model does.
    virtual void printQuality(int tier) { (void)tier; }

    /// The user tore the paper off at the perforation. Not something the
    /// guest can do; the host calls it when it clears the sheet.
    virtual void tearOff() {}

    /// The speed menu's pacing k (HostPacing.h): the mechanism runs k times
    /// faster in the host's time, and its noise is the x1 noise played k
    /// times faster — tempo AND pitch, like every sound source. Default:
    /// ignored.
    virtual void setHostPacing(double k) { (void)k; }
};

#endif // POM2_PRINTER_SOUND_SINK_H
