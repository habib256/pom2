// POM2 Apple II Emulator
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The 6502 code behind SmartPortCard's SmartPort entry, copied to $CE00 of the
// card's $C800 bank by SmartPortCard::buildC800, which patches the low bytes of
// the registers it drives (0x80 + register) to the card's slot:
//   write 0xE  BEGIN (resets the collector)
//   write 0x7  push byte (cmd first, then the 10 param-list bytes)
//   read  0xE  EXECUTE → A = SmartPort error code ($00 = ok)
//   read  0x9  pull next result byte (STATUS payloads, READ data)
//   read  0xB/0xC  result count lo / hi (bytes to pull via 0x9)
//   read  0x1/0x2  buffer pointer lo / hi, 0x8 the first page's start index
//   read  0xD  push page count (2 for WRITE, 3 for WRITE $09 — data streams
//              into reg 0x3, the legacy write machinery commits + latches errors)
//   read  0xF  post-stream error re-poll ($27 on a failed WRITE commit)
#pragma once

#include <cstddef>
#include <cstdint>

namespace pom2 {

inline constexpr uint8_t kSmartPortHandler[] = {
    // As the Liron ($CBFF php / sei, $CBE6 cld): the caller's P saved, no
    // IRQ mid-transfer (a handler using $42-$45 moved the live pointer),
    // and the return-address ADC in binary whatever the caller's D (bug
    // hunt 2026-12-09). PLP at the exit, before the carry is computed.
    0x08, 0x78, 0xD8,         // PHP / SEI / CLD
    // $42-$45 saved by a loop ($45 first): 4 bytes shorter than four
    // LDA/PHA pairs, so the whole handler stays within the 176 bytes it
    // always took — the bank past it is the real Liron firmware, which
    // the //c's own SmartPort code runs (2026-12-10: 3 bytes more and
    // the //c corpus titles never booted).
    0xA2, 0x03,               // LDX #3
    0xB5, 0x42, 0x48,         // LDA $42,X / PHA
    0xCA, 0x10, 0xFA,         // DEX / BPL -6
    0xBA, 0xBD, 0x06, 0x01, 0x85, 0x42, 0xBD, 0x07, 0x01, 0x85, 0x43, 0x8D,
    0x8E, 0xC0, 0xA0, 0x01, 0xB1, 0x42, 0x8D, 0x87, 0xC0, 0xC8, 0xB1, 0x42,
    0x85, 0x44, 0xC8, 0xB1, 0x42, 0x85, 0x45, 0xBA, 0x18, 0xBD, 0x06, 0x01,
    0x69, 0x03, 0x9D, 0x06, 0x01, 0xBD, 0x07, 0x01, 0x69, 0x00, 0x9D, 0x07,
    0x01, 0xA0, 0x00, 0xB1, 0x44, 0x8D, 0x87, 0xC0, 0xC8, 0xC0, 0x0A, 0xD0,
    0xF6, 0xAD, 0x8E, 0xC0, 0xD0, 0x49,
    // LDA $C0n1 / STA $44 / LDA $C0n2 / STA $45, padded: the three copy
    // loops stay where they were, for a session saved inside one.
    0xAD, 0x81, 0xC0, 0x85, 0x44, 0xAD, 0x82, 0xC0, 0x85, 0x45, 0xEA, 0xEA, 0xAE, 0x8C, 0xC0, 0xA0, 0x00, 0xE0,
    0x00, 0xF0, 0x0D, 0xAD, 0x89, 0xC0, 0x91, 0x44, 0xC8, 0xD0, 0xF8, 0xE6,
    0x45, 0xCA, 0xD0, 0xF3, 0xAE, 0x8B, 0xC0, 0xF0, 0x09, 0xAD, 0x89, 0xC0,
    0x91, 0x44, 0xC8, 0xCA, 0xD0, 0xF7,
    0xAE, 0x8D, 0xC0, 0xF0, 0x11, 0xAC, 0x88, 0xC0, 0xEA,   // LDX pages / BEQ / LDY start
    0xB1, 0x44, 0x8D, 0x83, 0xC0, 0xC8, 0xD0, 0xF8, 0xE6,
    0x45, 0xCA, 0xD0, 0xF3, 0xAD, 0x8F, 0xC0, 0xAA, 0x68, 0x85, 0x42, 0x68,
    0x85, 0x43, 0x68, 0x85, 0x44, 0x68, 0x85, 0x45,   // $42 first: the loop pushed $45 first
    // The exit, as the Liron's own ($CDC1 in liron-if.asm): A = error,
    // carry set iff A != 0, and X / Y = the byte count transferred, low /
    // high ($C0nB/$C0nC, the reply's size). The handler used to return
    // the error in X too and whatever the copy loop left in Y — 25 after
    // a DIB, read by a caller as a count of 6400 (bug hunt 2026-10-23).
    0x8A, 0x28,               // TXA / PLP         ; the error code, caller's P
    0xAE, 0x8B, 0xC0,         // LDX $C0nB         ; count, low
    0xAC, 0x8C, 0xC0,         // LDY $C0nC         ; count, high
    0xC9, 0x01, 0x60,         // CMP #1 / RTS
};
// Register-operand lo bytes (0x80+reg placeholders) → this slot's base.
inline constexpr size_t kSmartPortHandlerRegs[] =
    { 23, 30, 65, 73, 78, 83, 90, 99, 112, 117, 126, 131, 137, 148, 166, 169 };   // the prologue + the push loop
static_assert(sizeof(kSmartPortHandler) <= 176,
              "the $CE00 handler must stay within the 176 bytes it always took: the Liron firmware follows");

} // namespace pom2
