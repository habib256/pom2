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

// VidexVideotermCard — the Videx Videoterm 80-column card for the Apple ][ /
// ][+ (1980), catalog key `videoterm`. A port of [D] MAME
// `a2bus_videx80_device` (src/devices/bus/a2bus/a2videoterm.cpp @ dc524e15).
//
// [B] The CRTC is a "Hitachi HD46505SP": Videoterm manual p. 5-1 (page image);
// its parts list, p. A-3, allows "Hitachi HD46505SP/Motorola MCM6845". [B] That
// is the old number of the HD6845SP (Hitachi HLN062, 1981, p. 4, page image).
// The card: an HD6845S CRTC (Hd6845Crtc.h) clocked at 17.43 MHz / 9, 2 KB of
// video RAM, a 2 KB firmware EPROM of which the Apple sees 1 KB, and two 2 KB
// character generators (a "normal" set and an alternate one — inverse video
// on the stock card). Its picture is 80 × 24 cells of 9 × 9 dots = 720 × 216.
//
// Bus map (a2videoterm.cpp:379-471 @ dc524e15):
//   $C0nX even W   6845 address latch; odd R/W the selected register
//             ([B] schematic V8010, below: RS = A0; [D] MAME decodes 0/1 only)
//   $C0nX     ANY access, read or write, selects the VRAM bank
//             (offset >> 2) & 3 — so $C0n0/1 bank 0, $C0n4 1, $C0n8 2, $C0nC 3
//   $CnXX  R  firmware[$300 + low byte] (a mirror of $CB00-$CBFF); writes are
//             ignored — the firmware writes there only to claim $C800
//   $C800-$CBFF R  firmware[0..$3FF]
//   $CC00-$CDFF RW the 512-byte window onto the selected quarter of VRAM
//   $CE00-$CFFF    open bus
//   take_c800() = true (:122 @ dc524e15). A bus RESET resets the 6845 (:372-375
//   @ dc524e15) and nothing else on the board.
// [B] Videx Videoterm schematic V8010 ((c) Paul Davis, 10 Aug 1980, page image;
//     apple.asimov.net documentation/hardware/schematics/
//     videx_videoterm_schematics.pdf) settles four points MAME leaves open:
//       * 6845 /CS grounded, RS = A0, R/W = the bus's, E = DEVICE SELECT
//         inverted: even addresses latch, odd ones are the data register;
//       * the page latches (4013, D = A2/A3) take that clock with no R/W
//         term, and their S and R are grounded: RESET leaves the page;
//       * the $C800 latch is cleared by a 74LS139 over A9-A10: any access to
//         $CE00-$CFFF releases the window, and RESET does not reach it;
//       * the 74166's serial input is its own D0: the ninth dot repeats bit 0.
//     And a latch of A1 on each $C0nX access sets the dot counter to 8 dots a
//     cell instead of 9 (`eightDots_`): 640 dots a line, the character clock
//     9/8 faster, the bit 0 repeat gone. The v2.4 firmware keeps A1 = 0, so its
//     next access puts 9 back. [B] also the manual, p. 5-9 (page image): bit 1
//     "controls whether an eight or nine cell matrix width is being used"
//     ("there is no reason to change this"). [F] its state at power-on: 9 here.
//     NOT MODELLED: the picture blanks while the Apple is in the $CC00 window.
//     [B] V8010 (page image): U9 pin 5 ($CC00-$CDFF, no R/W term) clears U22,
//     which carries DISPEN and CURSOR, through a diode with C2 (100 pF) on the
//     line; [B] manual pp. 6-2/6-3 (page images) says it of writes. [F] How
//     long: the bus access, C2's recharge, then two character clocks for DISPEN.
//     Settled by: a scope on U22 pin 1, or a film of a fast screen fill.
//     In an EVEN slot $CnXX shows firmware[$200 + low] (A8 is the bus's A8).
//     [C] Firmware 2.1, slot independent, has the same 21 bytes at both pages.
// The v2.4 firmware hard-codes $C0B0/$C0B1, so it only works in SLOT 3
// ([B] Videoterm manual, errata p. ix, OCR: "THE VIDEOTERM MUST NOW BE
// PLACED only IN SLOT 3"; firmware 2.1 was slot independent); the card itself decodes
// wherever it sits.
//
// Glyphs (crtc_update_row, :473-500 @ dc524e15): 16 bytes per glyph, 128 glyphs per
// set, the byte index is the 6845 raster address (RA0-RA3; [B] schematic
// V8010: RA4 is not connected); 9 dots per cell, bits 7..0
// MSB first and then bit 0 AGAIN as the ninth dot ([B] schematic
// V8010, above; manual p. 6-2, text layer: "cell 1 contents are copied into
// cell 0" — said of "the graphics characters", done by the wire for every
// glyph. The UltraTerm's blank ninth dot is that card's own rule,
// VidexUltratermCard.h). VRAM bit 7 picks the
// alternate set. The cursor inverts the whole cell. VRAM wraps at 2 KB.
//
// Which picture the monitor shows is NOT something MAME models — MAME gives
// the card its own screen. On the real machine a "soft video switch" put the
// card's output on the monitor when the Apple was in TEXT mode with AN0 set:
// the firmware's init ends `STA $C059` (vterm24.dis LC82A), its re-entry does
// it again (LCA89), the return-to-40 escape does `STA $C058` (LC987), and the
// II+ RESET handler reads $C058 (Autostart $FA6F), so Ctrl-Reset gives the
// Apple picture back. izapple2 implements the same rule
// ([D] izapple2 cardVidexVideotern.go:131-139 @ 9d8aafa5). `ownsScreen()` below is that rule.
// [B] Videx Videoterm Installation and Operation Manual § 6 "Soft Video
//     Switch Theory of Operation" p. 6-6 (OCR; same text in Videx's "The Soft
//     Video Switch" leaflet, page image): the switch follows AN0 when "the
//     color killer is on" (TEXT), 40 columns otherwise; AN0 is "set to off by
//     Autostart on power up and reset"; on, 80 columns.
// [B] Videx schematic SVS-000 (24 Oct 1981, page image): the switch plugs into
//     the socket of the motherboard's 9334 (F14) and ANDs its pins 4 and 9
//     with two diodes; Apple II Reference Manual (Jan. 1978) Fig. S-10: pin 4
//     is TEXT MODE, pin 9 AN0. The "color killer" of the text is that latch
//     output, so a Revision 0 ][, which has no killer circuit, switches too
//     (an inference: no switch was seen running in one).
// DO NOT SWAP $C058/$C059 on the strength of that page: its next sentence,
//     "To turn annunciator zero on, a memory reference to $C058 (-16296) must
//     be made. To turn it off, $C059", is a TYPO. It contradicts Apple's map
//     ([B] AN0 off $C058, on $C059), the same paragraph (Autostart turns AN0
//     off by reading $C058), the manual's own installation step ("C058" to
//     see the 40-column screen) and the firmware listed in the same manual
//     (SETEXIT `STA $C059` at $C82A, `STA $C058` on the way out at $C995).
//     The firmware and Apple win: $C059 = AN0 on = the card's picture.

#ifndef POM2_VIDEX_VIDEOTERM_CARD_H
#define POM2_VIDEX_VIDEOTERM_CARD_H

#include "CardVideoSource.h"
#include "Hd6845Crtc.h"
#include "SlotPeripheral.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

class VidexVideotermCard : public SlotPeripheral, public pom2::CardVideoSource
{
public:
    static constexpr std::size_t kRomBytes     = 2048;  ///< EPROM (1 KB dumps pad with $FF)
    static constexpr std::size_t kCharSetBytes = 2048;  ///< 128 glyphs × 16 rasters
    static constexpr std::size_t kVramBytes    = 2048;  ///< [D] MAME a2videoterm.cpp:125 @ dc524e15
    static constexpr int kCellWidth  = 9;               ///< m_char_width
    static constexpr int kColumns    = 80;
    static constexpr int kRows       = 24;
    static constexpr int kPictureWidth  = 720;          ///< set_raw(..., 0, 720, ...) :200 @ dc524e15
    static constexpr int kPictureHeight = 216;          ///< set_raw(..., 0, 216) :200 @ dc524e15
    /// [B] Videx Videoterm schematic V8010 (10 Aug 1980), p. 1 (page image):
    /// Y1 is 17.430 MHz. [D] MAME HD6845S(..., 17.43_MHz_XTAL / 9) :204 @ dc524e15.
    static constexpr double kDotClockHz  = 17.43e6;
    static constexpr double kCharClockHz = kDotClockHz / 9.0;   ///< with 9-dot cells

    explicit VidexVideotermCard(int slot);

    int getSlot() const { return slot_; }

    /// Firmware: the 2 KB clone-card dump (MAME BIOS 0, `6.ic6.bin`, 60 Hz
    /// CRTC table) or the 1 KB Videx v2.4 (BIOS 1, 50 Hz). A 1 KB image is
    /// padded with $FF, MAME's ROMREGION_ERASEFF (:45 @ dc524e15). Other sizes refused.
    bool loadFirmware(const std::vector<uint8_t>& bytes);
    /// Character generators, 2 KB each. `alternate` empty = derive it as the
    /// bitwise inverse of `normal`: MAME's default alternate set `4.ic4.bin`
    /// IS that, byte for byte on every raster the card displays (0-8).
    bool loadCharRoms(const std::vector<uint8_t>& normal,
                      const std::vector<uint8_t>& alternate);
    bool firmwareLoaded() const { return firmwareLoaded_; }
    bool alternateIsDerived() const { return altDerived_; }
    /// A session's identity (kind 30): 1, the derived-alternate flag, the
    /// 2 KB firmware, the normal set, the alternate set unless derived. The
    /// install is all-or-nothing on size and flags, then the two loaders.
    void appendSessionIdentity(std::vector<uint8_t>& out) const;
    bool installSessionIdentity(const std::vector<uint8_t>& id);

    // ── Read-only views (display, tests, debug panels) ──────────────────
    const pom2::Hd6845Crtc& crtc() const { return crtc_; }
    const uint8_t* vram() const { return vram_.data(); }
    /// Byte offset of the VRAM quarter the $CC00 window shows (0/512/1024/1536).
    int vramBank() const { return bank_; }
    /// Dots a cell is wide: 9, or 8 after a $C0nX access with A1 set.
    int cellWidth() const { return eightDots_ ? 8 : kCellWidth; }

    // ─── SlotPeripheral ─────────────────────────────────────────────────
    std::string_view name() const override { return "Videx Videoterm"; }
    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    uint8_t slotRomRead      (uint8_t low8) override;
    // Side-effect-free view for the debugger (bug hunt 2026-11-18: without
    // it the stepper read $00 here and F8 over a call into this ROM ran away).
    bool peekSlotRom(uint8_t low8, uint8_t& out) const override { out = rom_[slotRomPage() + low8]; return true; }
    bool peekExpansionRom(uint16_t offset, uint8_t& out) const override
    {
        if (offset >= 0x400) return false;      // VRAM window / open bus
        out = rom_[offset];
        return true;
    }

    uint8_t expansionRomRead (uint16_t offset) override;
    void    expansionRomWrite(uint16_t offset, uint8_t v) override;
    bool    takesC800() const override { return true; }   // a2videoterm.cpp:122 @ dc524e15
    C800Driver c800Driver() const override { return C800Driver::Videoterm; }
    /// [B] Schematic V8010 (header): a 74LS139 over A10-A9 clears the latch
    /// on any access to $CE00-$CFFF. RESET does not reach it (the default).
    bool    releasesC800At(uint16_t offset) const override { return offset >= 0x600; }
    void    onReset() override;
    void    onPowerCycle() override;   // VRAM and the 6845 file do not survive power-off
    void    appendSnapshotState(std::vector<uint8_t>& out) const override;
    void    loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// Its window bank, its 6845 file and a digest of its 2 KB of VRAM: the
    /// 6502 stores there through $CC00 and reads it back later, a quarter
    /// at a time, and a replay must find the same.
    void    appendReplayWitness(std::vector<uint8_t>& out) const override;

    // ─── pom2::CardVideoSource ───────────────────────────────────────────
    bool ownsScreen(bool textMode, bool an0) const override { return textMode && an0; }
    int  pictureWidth()  const override { return kColumns * cellWidth(); }   // kPictureWidth or 640
    double dotClockHz()  const override { return kDotClockHz; }
    int  pictureHeight() const override { return kPictureHeight; }
    void paintPicture(uint32_t* dst, uint32_t lit, uint32_t dark,
                      uint64_t emuCycles, double cpuHz) const override;

    /// The CRTC frame index at emulated time `emuCycles` — what the cursor
    /// blink is a function of. Public for the render test.
    uint64_t crtcFrameAt(uint64_t emuCycles, double cpuHz) const;

private:
    int slot_;
    unsigned slotRomPage() const { return (slot_ & 1) ? 0x300u : 0x200u; }
    std::array<uint8_t, kRomBytes> rom_{};
    std::array<uint8_t, kCharSetBytes> charNormal_{};
    std::array<uint8_t, kCharSetBytes> charAlt_{};
    std::array<uint8_t, kVramBytes> vram_{};
    int  bank_ = 0;
    bool eightDots_ = false;   ///< the latch of A1 (header)
    bool firmwareLoaded_ = false;
    bool altDerived_ = true;
    pom2::Hd6845Crtc crtc_;

    void latchAddress(uint8_t low4) { bank_ = ((low4 >> 2) & 3) * 512; eightDots_ = (low4 & 2) != 0; }
};

#endif // POM2_VIDEX_VIDEOTERM_CARD_H
