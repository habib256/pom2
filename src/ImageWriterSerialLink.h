// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// ImageWriterSerialLink — what the ImageWriter II says BACK down its serial
// cable: the DTR level of the hardware handshake, the XON / XOFF characters
// of the software one, and the self-identification string. Pure logic, no
// clock and no card: `PrinterMechanism` feeds it the input buffer's free
// space at the machine's instant and hands the result to the Super Serial
// Card or the //c printer port (`SuperSerialCard::setPrinterDtr`,
// `queuePrinterReply`).
//
// [B] ImageWriter II Technical Reference (Apple, 1985), Appendix E p. 193,
// read on the page image:
//   Hardware handshake — "Whenever the input buffer has room left for less
//   than 30 characters, the printer sends a busy signal by setting the DTR
//   line false. The computer must stop transmission within the next 27
//   characters; if it does not, the excess data is lost. The DTR line is set
//   true again when there is room for at least 100 characters in the input
//   buffer. The DTR line is also set false when the printer is deselected".
//   XON/XOFF — "Whenever the input buffer has room left for less than 266
//   characters, the printer sends a CONTROL-S (XOFF) character ... An XOFF
//   character is also sent when the printer is deselected ... (unless an XOFF
//   has already been sent as described above). The printer sends a CONTROL-Q
//   (XON) character when there is room for at least 337 characters in the
//   input buffer (and an XOFF character was sent earlier), when the printer
//   is turned on, and when the printer is selected."
// p. 190: under XON/XOFF "the DTR line goes true (0) when the power is turned
// on, and remains true even if the printer is deselected or busy".
// Table E-1 p. 188: "Input Buffer Size: 2K bytes"; output "8 data bits ...
// space parity (8th bit set to 0)".
//
// "The excess data is lost" is NOT modelled while the printer is selected:
// POM2's input buffer keeps every byte a guest sends past the busy signal,
// so a program that never reads the handshake prints exactly what it
// printed before — a deliberate kindness, not a guess. [C] The silicon does
// lose it: IW II ROM listing (github.com/RealDeuce/iw2analysis @ d05862c0)
// $2116-$2123, the receive interrupt reads RXB, compares the count $AA00
// with the capacity $AA64 (`DEQ EA,BC`) and skips the append when they are
// equal — the byte is read and not stored (TR p. 190, "the excess data is
// lost").

#ifndef POM2_IMAGEWRITER_SERIAL_LINK_H
#define POM2_IMAGEWRITER_SERIAL_LINK_H

#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

struct ImageWriterSerialLink {
    /// DIP SW2-3: open = hardware handshake (factory), closed = XON/XOFF
    /// ([B] TR Table 2-1 p. 23).
    enum class Protocol : uint8_t { Hardware = 0, XonXoff = 1 };

    static constexpr long kBufferBytes   = 2048;   // TR Table E-1
    static constexpr long kDtrBusyBelow  = 30;     // TR p. 193
    static constexpr long kDtrReadyAt    = 100;
    static constexpr long kXoffBelow     = 266;
    static constexpr long kXonAt         = 337;
    static constexpr uint8_t kXon  = 0x11;         // CONTROL-Q
    static constexpr uint8_t kXoff = 0x13;         // CONTROL-S

    Protocol protocol = Protocol::Hardware;
    bool dtr      = true;    ///< the printer's DTR: true = ready
    bool xoffSent = false;
    bool selected = false;   ///< last seen; false so the first update is a power-on

    /// One look at the printer: `freeBytes` left in its input buffer (may
    /// be negative — POM2 keeps what a real one would drop), `selectedNow`
    /// = powered, on line and not soft-deselected. XON / XOFF characters to
    /// send are appended to `out`.
    void update(long freeBytes, bool selectedNow, std::vector<uint8_t>& out)
    {
        const bool selEdge = selectedNow != selected;
        selected = selectedNow;
        if (protocol == Protocol::Hardware) {
            xoffSent = false;
            if (!selectedNow)                      dtr = false;
            else if (dtr && freeBytes < kDtrBusyBelow) dtr = false;
            else if (!dtr && freeBytes >= kDtrReadyAt) dtr = true;
            return;
        }
        dtr = true;                                // p. 190
        if (selEdge && !selectedNow) {
            if (!xoffSent) { out.push_back(kXoff); xoffSent = true; }
            return;
        }
        if (selEdge && selectedNow) {              // power-on, or selected
            out.push_back(kXon);
            xoffSent = false;
        }
        if (!selectedNow) return;
        if (!xoffSent && freeBytes < kXoffBelow) { out.push_back(kXoff); xoffSent = true; }
        else if (xoffSent && freeBytes >= kXonAt) { out.push_back(kXon); xoffSent = false; }
    }

    /// The line idle and ready, as with the real handshake switched off.
    void release() { dtr = true; xoffSent = false; selected = false; }

    /// [B] TR p. 89, Table 6-7: `ESC ?` answers "IW10CF — Where IW indicates
    /// an ImageWriter printer, 10 indicates a 10-inch carriage width, C is
    /// sent if a color ribbon is in place, and F is sent if the SheetFeeder
    /// is installed", in ASCII with the eighth bit 0; the TR shows no
    /// terminator. [C] ImageWriter II ROM listing (github.com/RealDeuce/
    /// iw2analysis @ d05862c0, disasm/iw2_upd7810_full.lst) $217A-$219D:
    /// the builder stores `I W 1 0` at $AA83, the conditional `C` / `F`,
    /// then `MVI A,$0D; STAX (HL+)` and `MVI A,$00; STAX (HL)`; the sender
    /// at $21DC (`LDAX (HL); NEI A,$00; RETS; MOV TXB,A`) stops AT the NUL —
    /// so the CR goes up the line and the NUL does not. (Whether `C` / `F`
    /// are written rests on bytes MAME's decoder garbles, $2190 / $2195: that
    /// part is the TR's.) [F] Not yet seen on a wire. Settled by: `ESC ?`
    /// captured off a real ImageWriter II's TxD line.
    static std::string identification(bool colourRibbon, bool sheetFeeder)
    {
        std::string s = "IW10";
        if (colourRibbon) s += 'C';
        if (sheetFeeder)  s += 'F';
        s += '\r';
        return s;
    }
};

} // namespace pom2

#endif // POM2_IMAGEWRITER_SERIAL_LINK_H
