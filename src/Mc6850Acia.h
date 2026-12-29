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

// Mc6850Acia — Motorola MC6850 ACIA with a TIMED transmitter: a character
// takes its frame's bit times to leave, and the Transmit Data Register only
// empties when the shift register takes it. The Passport MIDI card's MIDI
// line (PassportMidiCard) is the reason: a MIDI program paces itself on
// TDRE, and a line that is "infinitely fast" (Ccs7710Card's model, right for
// a terminal) hands it a byte every poll.
//
// [B] Motorola MC6850 data sheet (May 1975), "Device Operation" and
// Table 1 (pp. 5-8):
//   * control CR1:0 — ÷1, ÷16, ÷64, 11 = master reset (clears the status
//     but CTS/DCD, initialises receiver and transmitter); CR4:2 word select
//     (7E2, 7O2, 7E1, 7O1, 8N2, 8N1, 8E1, 8O1); CR6:5 — 00 RTS low, 01 RTS
//     low + transmit interrupt, 10 RTS high, 11 RTS low + a break level;
//     CR7 receive interrupt.
//   * status b0 RDRF, b1 TDRE, b2 DCD, b3 CTS, b4 FE, b5 OVRN, b6 PE, b7 IRQ.
//   * TDR: "If the transmitter is idling … the transfer will take place
//     within one bit time of the trailing edge of the Write command. If a
//     character is being transmitted, the new data character will commence
//     as soon as the previous character is complete." TDRE goes high at the
//     transfer.
//   * 7-bit words: data bit 7 is "don't care"; the parity bit follows the
//     last data bit.
// [F] Where in that first bit time the transfer lands depends on the phase
// of the free-running bit clock; POM2 transfers at the write. Settled by: a
// scope on TxD against the write strobe.
//
// [B] Motorola 1983 8-Bit data book pp. 3-501/3-502 (page images): the same
// divide, word-select and transmit tables; master reset "does not affect other
// Control Register bits".
//
// [B] Motorola MC6850 pp. 8–9: a second completed frame is lost while the
// RDR is full. OVRN appears after that valid byte is read. RDRF stays set
// through the error until the next data read. The separate host burst
// helper can buffer up to kMaxQueued bytes outside the simulated chip.
//
// [B] Passport MH-02 manual p. 34 (page image): MIDI uses neither CTS
// nor DCD. POM2 holds both active so the ACIA can transfer data.
// [F] Verify the levels at pins 23 and 24 on a Passport board. [A] A
// photo of Yamaha's board shows them tied together.
//
// Time is the owner's: `tick` takes bus ticks, `setTiming` says how many bus
// ticks one transmit clock cycle lasts. Characters that finish leaving are
// handed back with the bus time they ended at, as the byte an 8N1 receiver
// (a MIDI IN) assembles from the wire.

#ifndef POM2_MC6850_ACIA_H
#define POM2_MC6850_ACIA_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace pom2 {

class Mc6850Acia
{
public:
    struct Sent {
        double  at;      ///< bus time (ticks since construction) the stop bit ended
        uint8_t byte;    ///< what an 8N1 receiver read off the wire
        bool    framed;  ///< false: the receiver saw a framing error (no stop bit)
    };

    /// [E] Characters held for the guest beyond the RDR; see the header.
    static constexpr std::size_t kMaxQueued = 4096;

    /// Bus ticks per cycle of the transmit/receive clock input.
    void setTiming(double busTicksPerTxClock);

    /// Power on: held in reset until a master reset. [B] MC6850 data sheet p. 4-531 (image).
    void powerOn();

    uint8_t status() const;
    uint8_t readData();
    void    writeControl(uint8_t v);
    void    writeData(uint8_t v);
    /// Samples after a valid start, data LSB first, optional parity, first stop.
    void    receiveSamples(uint16_t samples);
    /// One already decoded, error-free character at its arrival time.
    void    receiveFrame(uint8_t v);
    /// Unpaced host input. Excess bytes wait outside the RDR.
    void    receive(uint8_t v);

    /// Advance `busTicks`; characters whose stop bit ends are appended.
    void tick(double busTicks, std::vector<Sent>& out);

    bool irq() const { return (status() & 0x80) != 0; }
    bool inReset() const { return (control_ & 0x03) == 0x03; }
    uint8_t control() const { return control_; }
    double now() const { return now_; }
    /// A character is leaving the shift register.
    bool shifting() const { return shifting_; }
    /// Bus ticks one character of the current word format takes.
    double frameTicks() const;

    /// `ACI1`, control, TDR, shift byte, RDR, flags, the time left on the
    /// character in 1/16 bus tick (u32) — then, flag bit 4 set, the bus
    /// time and the character's end as IEEE doubles (16 bytes). The 1/16
    /// remainder was the whole record until 2026-11-30, and it truncated: a
    /// character whose end fell less than 1/16 tick past a whole tick (from
    /// the 334th back-to-back MIDI byte on an NTSC machine) ended one tick
    /// EARLY after a load. The two times, restored bit for bit, make the
    /// restored chip the saved one. A record without them (bit 4 clear) loads
    /// as it always did, and is written back in its own form until the next
    /// character starts, so it stays canonical.
    void appendState(std::vector<uint8_t>& out) const;
    bool loadState(const uint8_t* data, std::size_t len);

private:
    void acceptData(uint8_t v, uint8_t errors);
    void startShift(double at);
    double bitTicks() const;
    int frameBits() const;
    Sent wireByte(uint8_t v, double at) const;

    double  txClock_ = 1.0;     // bus ticks per transmit clock cycle
    double  now_ = 0.0;
    uint8_t control_ = 0x03;
    uint8_t tdr_ = 0;
    bool    tdrFull_ = false;
    bool    shifting_ = false;
    uint8_t shiftByte_ = 0;
    double  shiftEnd_ = 0.0;
    uint8_t rdr_ = 0;
    uint8_t rxErrors_ = 0;  // FE and PE for the unread character
    bool    rdrf_ = false;
    enum class Overrun : uint8_t { None, Pending, Visible };
    Overrun overrun_ = Overrun::None;
    bool    legacyTime_ = false;   // loaded from a record with no exact times
    std::deque<uint8_t> rx_;
};

} // namespace pom2

#endif
