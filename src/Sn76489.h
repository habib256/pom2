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

// Sn76489 — the REGISTER side of a Texas Instruments SN76489 PSG: the eight
// registers and the one-byte-at-a-time write protocol that fills them. The
// split is the AY's (`Ay3_8910.h` register side / `AyPsgSynth.h` audio
// thread): this header is what the CPU thread runs on every store, and what
// a snapshot carries; `Sn76489Synth.h` owns the counters, the noise shift
// register and the sound, on the audio thread. The synth runs the SAME
// `write()` on its own copy of these registers when it replays a stamped
// byte, so the two sides cannot disagree about what a byte did.
//
// Registers (the chip's own numbering, R0-R7):
//   R0 tone 1 divider (10 bits)   R1 tone 1 attenuation (4 bits)
//   R2 tone 2 divider             R3 tone 2 attenuation
//   R4 tone 3 divider             R5 tone 3 attenuation
//   R6 noise control (3 bits: FB, NF0, NF1 in TI order)   R7 noise attenuation
//
// The write protocol — [B] TI SN76489AN data sheet, "Data formats" (the
// first byte `1 R2 R1 R0 F3 F2 F1 F0`, the second `0 x F9-F4`; [B] data
// sheet p. 2, page image: its own labels make F0 the MSB and F9 the LSB —
// this file numbers the bits conventionally, F0 = bit 0), and
// [D] MAME src/devices/sound/sn76496.cpp `sn76496_base_device::write`
// @ mame0289 (f34f0250) :333-389:
//   * A byte with bit 7 set LATCHES a register (bits 6-4) and writes its
//     low four bits (bits 3-0).
//   * [B] SN76489AN §§4, 6: successive data bytes replace the HIGH six
//     bits of the same tone divider. D6 is unused. TI Applications Report
//     Example 2 sends $A8 $13 for tone 2, divider 312.
//     [D] MAME also accepts data bytes on an attenuator or noise control
//     and uses the low bits there. TI describes only single-byte writes
//     for those registers.
//   * Tones and attenuation: [B] data sheet, "Operation" 1 (page image): the
//     counters run at N/16, f = N/32n; attenuator weights 2, 4, 8 and 16 dB,
//     all four = off. It states no power-on value and no meaning for divider 0.
//   * Any write to R6 restarts the noise shift register and drops the noise
//     output with it ([B] data sheet, "Operation" 2, page image: "Whenever the noise control register
//     is changed, the shift register is cleared"; [D] MAME @ mame0289 :386
//     re-seeds it with the feedback mask, latch or data byte alike, and
//     @ 0392dc17 :390-391 also sets the output; the output side is
//     `Sn76489Synth.h` `write()`).
//
// No reads: the chip has no read path (data bus is input only).

#ifndef POM2_SN76489_H
#define POM2_SN76489_H

#include <cstdint>

namespace pom2 {
namespace sn {

/// What distinguishes the members of the family, as MAME tabulates them
/// (the `sn76496_base_device` constructor arguments).
struct ChipVariant {
    uint32_t feedbackMask;   ///< bit the noise feedback enters at (= 1 << (length - 1))
    uint32_t whiteTap1;      ///< the two taps XORed for white noise
    uint32_t whiteTap2;
    bool     negate;         ///< output polarity inverted
    const char* name;
};

/// The original SN76489 (SN76489N — N is the plastic package): a 15-bit
/// noise register, taps bits 0 and 1 fed back into bit 14, inverted output.
/// [D] MAME sn76496.cpp @ mame0289 :191 `sn76489_device` (0x4000, 0x01,
/// 0x02, negate); its header lists the N among the "verified chips", "15-bit
/// shift register with taps on bits D and E, output on E". [A] for the A
/// part: SMS Power "SN76489" (Maxim), from samples of the BBC Micro and the
/// ColecoVision, "the tapped bits are bits 0 and 1 ($0003), fed back into
/// bit 14". The A variant below gives the same bit sequence, two shifts
/// later, so those samples hold for it here too. [F] That an SN76489N was
/// recorded: settled by its noise. The TI data sheet gives neither
/// the length nor the taps. [D] only for the polarity (MAME's `negate`; it
/// is inaudible behind the card's coupling capacitors).
inline constexpr ChipVariant kSN76489  { 0x4000u,  0x01u, 0x02u, true,  "SN76489"  };
/// The SN76489A: a 17-bit register, taps bits 2 and 3, output not inverted.
/// [D] MAME @ mame0289 :196 `sn76489a_device` (0x10000, 0x04, 0x08). Not on
/// the A.L.F. card (its photo shows SN76489N parts); here for the record.
inline constexpr ChipVariant kSN76489A { 0x10000u, 0x04u, 0x08u, false, "SN76489A" };

struct Registers {
    /// R0-R7 at power-on: every register 0 — dividers 0 (= 1024) and every
    /// attenuator at 0, i.e. FULL volume. [D] MAME sn76496.cpp
    /// `device_start` @ mame0289 (:238-253; its BTANB note at :144-145 is
    /// the low beep this makes at cold boot). [B] ALF's own manual says the
    /// same thing of the real card: "Upon power on, the music card will
    /// generally produce random tones at high volumes" (Music Cards MC1 &
    /// MC16, 1983, § 7), and gives the loop that silences it. [B] TI Japan, SN76489 application
    /// note, p. 12 § 7-1 a) (page image, in Japanese): at power-on the sound of every block is
    /// undefined, so first write attenuation OFF to each. [F] What the latches really hold; zeros
    /// are the deterministic stand-in.
    uint16_t reg[8]  = { 0, 0, 0, 0, 0, 0, 0, 0 };
    /// The register a data byte goes to: R0 at power-on, so a data byte with
    /// no latch before it lands in tone 1's high six bits ([D] MAME :238,
    /// `m_last_register` = 0 on the TI chips).
    uint8_t  latched = 0;

    /// One byte from the data bus. Returns true when it restarts the noise
    /// shift register (a write to R6, latch or data form).
    /// [B] TI SN76489AN data sheet, frequency transfer diagram: the latch
    /// byte carries the low four period bits, the data byte the high six.
    bool write(uint8_t data)
    {
        int r;
        if (data & 0x80) {
            r = (data >> 4) & 0x07;
            latched = static_cast<uint8_t>(r);
            reg[r] = static_cast<uint16_t>((reg[r] & 0x3F0) | (data & 0x0F));
        } else {
            r = latched;
            if (r == 0 || r == 2 || r == 4)
                reg[r] = static_cast<uint16_t>((reg[r] & 0x00F) | ((data & 0x3F) << 4));
            else
                reg[r] = static_cast<uint16_t>((reg[r] & 0x3F0) | (data & 0x0F));
        }
        if (r & 1) reg[r] &= 0x0F;           // attenuators are 4 bits
        if (r == 6) { reg[6] &= 0x07; return true; }
        return false;
    }

    /// The divider of tone channel `ch` (0-2) as the counter uses it: a
    /// divider of 0 counts 1024. [B] TI data sheet: a 10-stage counter,
    /// "the period ... is twice the value of the period register".
    /// [D] MAME @ mame0289 :356-358 (`m_period[c] = 0x400` for 0 on the TI
    /// chips: "All the TI-made PSG chips act as if the frequency was set to
    /// 0x400 if 0 is written", :35). [A, by report] On "a real SN76489" a 0
    /// "gives the lowest pitched note" (sigMate, gendev.spritesmind.net
    /// p=15270, 2012-05-05; heard, not scoped). [F] The exact count; settled
    /// by a scope on a real SN76489N given divider 0. A.L.F.'s own
    /// software never writes 0 (its range is 1-1023, manual § 7).
    uint16_t period(int ch) const
    {
        const uint16_t v = reg[ch * 2];
        return v ? v : uint16_t{0x400};
    }
    uint8_t attenuation(int ch) const { return static_cast<uint8_t>(reg[ch * 2 + 1] & 0x0F); }
    uint8_t noiseControl() const { return static_cast<uint8_t>(reg[6] & 0x07); }

    /// Every field in range: what a snapshot loader requires before
    /// accepting a blob.
    bool valid() const
    {
        if (latched > 7) return false;
        for (int r = 0; r < 8; ++r) {
            const uint16_t limit = (r == 0 || r == 2 || r == 4) ? 0x3FF : (r == 6 ? 0x07 : 0x0F);
            if (reg[r] > limit) return false;
        }
        return true;
    }
};

}  // namespace sn
}  // namespace pom2

#endif  // POM2_SN76489_H
