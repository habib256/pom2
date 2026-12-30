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

// VidexUltratermCard — the Videx UltraTerm (1983), catalog key `ultraterm`:
// the Videoterm's successor, 80 to 160 columns and up to 48 lines, with its
// own video switch. A port of [D] MAME `a2bus_videx160_device`
// (src/devices/bus/a2bus/a2ultraterm.cpp @ mame0289, R. Belmont), with [D] izapple2's
// `cardVidexUltraterm.go` @ 9d8aafa5 (after the UltraTerm manual) where MAME is silent.
//
// The card ([D] a2ultraterm.cpp:62-63, :89-93, :138, :181 @ mame0289): an HD6845S
// (Hd6845Crtc.h) clocked at 17.43 or 28.7595 MHz / 9, 4 KB of video RAM, a 4 KB firmware EPROM,
// a 4 KB character ROM (a high- and a low-density set of 128 glyphs × 16 rasters).
//
// Bus map (a2ultraterm.cpp:254-382 @ mame0289):
//   $C0n0 W   6845 address latch           $C0n1 R/W  the selected register
//   $C0n2 R/W control 1 (MCP)              $C0n3 R/W  control 2 (attributes)
//             A0-A1 choose the register, reads and writes alike, so
//             $C0n4-$C0nF mirror $C0n0-$C0n3; while MCP bit 4 is 0
//             (Videoterm mode) EVERY access also selects the 512-byte VRAM
//             block from A2-A3, as on the Videoterm.
//             [B] App. Y § Y.1 (page image): "The device selected is
//             determined by the two low-order address bits". [B] Schematic
//             (below): A2-A3 reach U10 and U11 only, no decoder. Doubt: A1's
//             pin is not visible in the drawing, so it is not complete, and
//             the ch. 8 table gives $C0n4-$C0nF writes no function.
//             [D] izapple2 cardVidexUltraterm.go:104-146 @ 9d8aafa5 mirrors
//             too; MAME a2ultraterm.cpp:258-315 @ b2a182f0b7 decodes
//             $C0n0-$C0n3 only, not followed. `STA $C0n6` is control 1.
//             [B] Videx UltraTerm manual ch. 8 pp. 8-9/8-10 (page image): W
//             $C0B0 CRTC address, $C0B1 CRTC data, $C0B2 MCP, $C0B3
//             attributes; R $C0B0/4/8/C select block 0-3, R $C0B2 "Select
//             Apple 40-col. video signal"; every other cell "No Effect"
//             ("no predictable effect"). App. Y § Y.4 (page image):
//             the block bits "are latched from Apple addresses A3 and A2
//             when the slot-dependent I/O locations are read" — silent on
//             writes; POM2 latches on both, and the firmware only reads.
//             [F] The write latch: the PAL equations or a card.
//             READS of $C0n2/$C0n3 return control 1/2. [B] Manual p. 8-9
//             (page image): of the reads, "the data byte that you read has
//             no significance"; p. 8-10 table: READ $C0B1 and $C0B3 "No Effect"
//             — while App. C (text layer) says some CRTC registers "can
//             also be read" (kept), and p. 8-10's "write $C0B0: Select
//             UltraTerm video" / "read $C0B2: Select Apple 40-col. video"
//             contradict its own bit table and § Y.7 (MCP bit 6, followed;
//             [F] whether the two accesses also switch). Its bit 4 is
//             printed the wrong way round ("0 = 256-Byte Pages"): [B] the
//             firmware listing, App. F p. F.3 (page image), MPADDR = $10,
//             "BLOCK ADDRESS MODE" for 0, "PAGE ADDRESS MODE" for 1; the
//             schematic agrees (U9 /4Q is U11's word select).
//             Returning ctrl1/ctrl2 is [D] MAME a2ultraterm.cpp:267-277 @ mame0289
//             and izapple2 cardVidexUltraterm.go:127-138 @ 9d8aafa5 only;
//             [C] neither firmware dump (B537, B5C9) reads them, it only
//             stores there.
//             Open, [D] against [B]; settled by: a read of $C0n2 on a real
//             card (or the Videx1/2 PAL equations).
//   $CnXX  R  firmware[slot × $100 + low byte]: the low 2 KB holds one copy
//             per slot. Writes ignored (they claim $C800).
//   $C800-$CBFF R  firmware[$800 + offset]
//   $CC00-$CFFF R  MCP bit 7 set: firmware[$C00-$FFF]; clear: video RAM
//               at $CC00-$CDFF, nothing above.
//               W  always video RAM. Window: 512-byte block (Videoterm mode;
//               a write above $CDFF is mirrored, [F]) or the 256-byte page MCP bits 0-3 name.
//   take_c800() = true.
//
// "Schematic": [B] Videx UltraTerm manual, App. S p. S.1, page image, in the
//     scan apple2online.com/wp-content/uploads/Videx-UltraTerm-Manual-KB.pdf
//     (PDF p. 151; the page is blank in the asimov scan).
//
// MCP (control 1): bit 7 firmware page at $CC00, bit 6 the video switch
// (the card's picture on the monitor — `ownsScreen`), bit 5 the 28.7595 MHz
// clock, bit 4 256-byte pages (else Videoterm 512-byte blocks), bits 0-3 the
// page. RESET clears bits 7-4: Apple video, Videoterm mode.
// The video switch is a flip-flop of its own: loaded from bit 6 by a write of
// control 1, SET by a CPU write to video RAM, cleared by RESET.
// [B] Schematic: U24 has D = D6, clock = U9's, /CLR = RESET, and /PRE on the
//     net of the VRAM /WE and of U2's /OE (U16 pin 19). [F] That U16, a PAL, pulls the
//     net low for a CPU write only is read from what the net drives. A write
//     that releases the window ($CFE0-$CFFF, below) is left out: [C] the
//     card's own SHUTUP routine ($CB1E, listing p. F.19) is STA $CFFF, and a
//     picture brought back by every other card's release would not be
//     usable. Settled by: the PAL equations or a card.
// The window is released by $CFE0-$CFFF, not $CFFF alone (releasesC800At).
// [B] Schematic (page image): the bus decoders are U4 (A5-A10) and U5 (A0,
//     A10-A15; A1 must reach it too, but is not drawn). A2-A4 go to neither,
//     so $CFFF cannot be told from $CFE3. [B] App. Y § Y.2 (page image):
//     firmware bank 2 overlays "$CC00 to $CFE0". § Y.1 only says the PALs
//     detect "$CF00 to $CFFF" and act "when $CFFF is addressed".
// [C] Both fuse dumps below hold that term: A5-A10 all 1. [F] A0 or A1
//     joined to it in U5. Settled by: reads of $CFE0 and $CFFE on a card.
// LEAD, followed for the release only: [C] two fuse dumps exist, ult_2a313.jed and ult_251c.jed
//     (MAME's a2ulttrm / a2ultrme sets, RetroBIOS @ 441d4129). Read as a
//     PAL14L8 with U4's pin names, they decode video RAM at $CC00-$CDFF only,
//     as Videx's OEM guide says of reads (expansionRomRead). [B] Videx's letter
//     to owners of 27 March 1985 (page image): the 251C is the PAL of socket U4.
//     [F] Some outputs read as stuck low, and pins 7-10 have no name.
// [B] Schematic: the page latch U11 has no clear, so RESET leaves the
//     window's block; [F] a clock from the PAL U5 during RESET.
//
// Control 2: bit 7 attributes from the DIP switches; bit 2 the
// standard-density glyphs (0 = high density); for characters with VRAM bit 7 set, bit 4 highlight and bit 5
// inverse; with bit 7 clear, bit 0 highlight and bit 1 inverse
// (crtc_update_row).
// The switches, as shipped: characters with bit 7 clear lowlight normal, with
// bit 7 set lowlight INVERSE, i.e. attributes $20 (kDipAttributes; the other
// positions are not offered).
// [B] UltraTerm manual § 5.d, pp. 5-6/5-7 (page image): "switches 1, 2 and 3
//     were set in the RIGHT position and switch 4 was set in the LEFT
//     position ... This will give you the expected normal and inverse
//     displays when you use the appropriate commands in BASIC."
// [B] Schematic: S1-S3 closed ground U17's highlight 0, inverse 0 and
//     highlight 1 inputs, S4 open leaves /inverse 1 low (R5): $20.
// [D] MAME a2ultraterm.cpp:71 @ mame0289 `CT2_USEDIPS`: bit 7 selects them
//     (it then draws plain text, as POM2 did until 2026-12-23).
// [C] Both firmware images need it: in every mode they write control 2 = $80
//     or $84 (table at +$9B5), and store INVERSE characters with bit 7 set.
// [B] Schematic: control 2 is U17 (D0, D1, D4, /D5; word select = D7, 1 =
//     the switches) plus two latches of U8 (D2, D3); D6 goes nowhere, so
//     p. 8-11's "bit 6 = the character set of the bit-7 characters" is
//     wrong. [B] Videx's OEM Programming Guidelines (Jan. 1984) PDF p. 5:
//     bits 6 and 3 "Unused". [F] D3 still enters the timing PAL (U16 pin 9).
// [F] App. Y § Y.5 (page image) loads the switches into this register
//     "whenever the Apple RESET line is pulled low"; the schematic takes
//     RESET to U9, U15 and U24 only, and POM2, as MAME, keeps control 2.
//     Settled by the PAL equations or a card.
//     [C] Software never meets the bit-6 account: Ctrl-W in both firmware
//     images (+$E0A) keeps bits 0-2 of the first digit and puts two bits of
//     the second in 4-5; bit 6 is never written, and bit 2 serves both kinds
//     of character, as § Y.8 says. [B] Videx UltraTerm Quick Reference Guide,
//     1983 (page image): bit 0 highlight, bit 1 inverse, bit 2 alternate set.
//
// Glyph dots: bits 7..0, then a ninth dot that is OFF except for the
// line-drawing and block-graphics codes $00-$1F (VRAM bit 7 ignored), where
// bit 0 is repeated so those glyphs join cell to cell.
// [B] Videx UltraTerm Installation and Operation Manual, App. Y § Y.5 (PDF
//     p. 148, page image): "The ninth dot is normally off, resulting in a
//     space between characters. Sections of U27 and U28 and U34 are used to
//     select certain characters (the line drawing and graphics characters)
//     which will have the eighth dot duplicated into the ninth dot position."
// [B] Same manual, App. B § B.2 p. B-2 (page image): the set holds "sixteen
//     block graphics characters and sixteen line-drawing characters", rows 0
//     and 1 of Fig. B.2, i.e. codes $00-$0F and $10-$1F (ch. 8, OCR: shown by
//     the Ctrl-Z @..._ command).
// [D] izapple2 cardVidexUltraterm.go:331-336 @ 9d8aafa5: `char&0x7f < 0x20`
//     repeats, anything else blank — the rule taken. [D] MAME a2ultraterm.cpp
//     @ b2a182f0b7 repeats bit 0 for EVERY glyph (POM2 until 2026-12-10): the
//     manual says otherwise, so do not "align" back on it.
// [B] Schematic: U28 is the NOR of character bits 5 and 6, NANDed in U27 with
//     the character ROM's O0 into U22's serial input: $00-$1F, bit 7 unseen.
// The cursor inverts its cell, ninth dot included; over an inverse cell it
// shows the character normal. [B] Schematic: CURSOR XOR the inverse attribute
// (U26 pins 9-10-8) XORs the serial dots (U26 pins 12-13-11). U19's outputs 7
// and 12 are exchanged in the drawing (inverse would clear U18 in blanking,
// against App. B p. B-1's note); the cursor is an XOR either way. [D] izapple2
// inverts too; MAME paints `data = 0xFF`, not followed. Lowlight is 3/4 of
// highlight: [B] schematic, computed, 0.73 above black with typical TTL levels
// (R5 1K, R6 220, R7 330, CR2-CR3), 0.58-0.85 over the parts' range ([D]
// izapple2 has 3/4; MAME's grey levels $55/$FF would make normal text a
// third as bright).
//
// The picture is R1 × 9 dots by R6 × rasterCount() rasters (R9 + 2 in
// interlace sync & video), clamped to 1440 × 1024: an interlaced mode
// (80 × 48, 128 × 32…) paints both fields' rasters into one frame.

#ifndef POM2_VIDEX_ULTRATERM_CARD_H
#define POM2_VIDEX_ULTRATERM_CARD_H

#include "CardVideoSource.h"
#include "Hd6845Crtc.h"
#include "SlotPeripheral.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

class VidexUltratermCard : public SlotPeripheral, public pom2::CardVideoSource
{
public:
    static constexpr std::size_t kRomBytes  = 4096;
    static constexpr std::size_t kCharBytes = 4096;
    static constexpr std::size_t kVramBytes = 4096;
    static constexpr int kCellWidth = 9;
    static constexpr int kMaxWidth  = 160 * kCellWidth;
    static constexpr int kMaxHeight = 64 * 16;
    // [B] Schematic: crystals Y2 17.430 MHz, Y1 28.7595 MHz.
    static constexpr double kLowClockHz  = 17.43e6;
    static constexpr double kHighClockHz = 28.7595e6;
    /// MAME ROM sets: a2ulttrm (original) and a2ultrme (enhanced //e,
    /// MouseText in place of the line-drawing glyphs).
    static constexpr const char* kRomPath     = "roms/videx_ultraterm_frm_b537.bin";
    static constexpr const char* kCharPath    = "roms/videx_ultraterm_chs_7859.bin";
    static constexpr const char* kRomPathEnh  = "roms/videx_ultraterm_enh_frm_b5c9.bin";
    static constexpr const char* kCharPathEnh = "roms/videx_ultraterm_enh_chs_5604.bin";

    // MCP bits ([D] MAME a2ultraterm.cpp:65-69 @ mame0289).
    static constexpr uint8_t kMemSel  = 0x80;
    static constexpr uint8_t kVidSel  = 0x40;
    static constexpr uint8_t kClkSel  = 0x20;
    static constexpr uint8_t kPages256 = 0x10;
    // Control 2: bit 7 and what the DIP switches then say (header comment).
    static constexpr uint8_t kUseDips       = 0x80;
    static constexpr uint8_t kDipAttributes = 0x20;

    explicit VidexUltratermCard(int slot) : slot_(slot) { rom_.fill(0xFF); }

    /// Both 4 KB; false (and nothing loaded) otherwise.
    bool loadRoms(const std::vector<uint8_t>& firmware, const std::vector<uint8_t>& chars);
    /// A session's identity (kind 31): 1, the 4 KB firmware, the 4 KB
    /// character ROM; the install is loadRoms.
    void appendSessionIdentity(std::vector<uint8_t>& out) const;
    bool installSessionIdentity(const std::vector<uint8_t>& id);

    // ── Read-only views (display, tests) ────────────────────────────────
    const pom2::Hd6845Crtc& crtc() const { return crtc_; }
    const uint8_t* vram() const { return vram_.data(); }
    uint8_t control1() const { return ctrl1_; }
    uint8_t control2() const { return ctrl2_; }
    /// Byte offset of the VRAM window's base.
    int windowBase() const { return (ctrl1_ & kPages256) ? (ctrl1_ & 0x0F) * 256 : block512_; }
    /// VRAM as the display walks it: 2 KB in Videoterm mode, 4 KB in pages.
    /// [B] Schematic: U28 holds VRAM A11 at 0 in block mode; MA12-13 unwired.
    uint16_t displayMask() const { return (ctrl1_ & kPages256) ? 0x0FFF : 0x07FF; }

    // ─── SlotPeripheral ─────────────────────────────────────────────────
    std::string_view name() const override { return "Videx UltraTerm"; }
    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    uint8_t slotRomRead      (uint8_t low8) override;
    // Side-effect-free view for the debugger (bug hunt 2026-11-18: without
    // it the stepper read $00 here and F8 over a call into this ROM ran away).
    bool peekSlotRom(uint8_t low8, uint8_t& out) const override
    {
        out = rom_[std::size_t(slot_) * 0x100 + low8];
        return true;
    }

    uint8_t expansionRomRead (uint16_t offset) override;
    /// ROM, or the VRAM window the card maps at $CC00 — whichever the CPU
    /// would read; neither branch has a side effect.
    bool peekExpansionRom(uint16_t offset, uint8_t& out) const override;
    void    expansionRomWrite(uint16_t offset, uint8_t v) override;
    bool    takesC800() const override { return true; }
    /// [B] A2-A4 reach no decoder on the board (header).
    bool    releasesC800At(uint16_t offset) const override { return offset >= 0x7E0; }
    void    onReset() override;
    void    onPowerCycle() override;   // VRAM, control 2 and the 6845 file
    void    appendSnapshotState(std::vector<uint8_t>& out) const override;
    void    loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// Its two control registers, its window block, its 6845 file and a
    /// digest of its 4 KB of VRAM: the 6502 stores there through $CC00 and
    /// reads it back later, and a replay must find the same.
    void    appendReplayWitness(std::vector<uint8_t>& out) const override;

    // ─── pom2::CardVideoSource ───────────────────────────────────────────
    /// The card's own video switch (header) — no AN0, unlike the Videoterm.
    bool ownsScreen(bool, bool) const override { return videoSwitch_; }
    int  pictureWidth()  const override;
    double dotClockHz()  const override { return (ctrl1_ & kClkSel) ? kHighClockHz : kLowClockHz; }
    int  pictureHeight() const override;
    void paintPicture(uint32_t* dst, uint32_t lit, uint32_t dark,
                      uint64_t emuCycles, double cpuHz) const override;

private:
    void selectBlock(uint8_t low4)
    {
        if (!(ctrl1_ & kPages256)) block512_ = ((low4 >> 2) & 3) * 512;
    }
    std::size_t windowIndex(uint16_t offset) const
    {
        const std::size_t mask = (ctrl1_ & kPages256) ? 0xFF : 0x1FF;
        return (offset & mask) + std::size_t(windowBase());
    }

    int slot_;
    std::array<uint8_t, kRomBytes> rom_{};
    std::array<uint8_t, kCharBytes> chars_{};
    std::array<uint8_t, kVramBytes> vram_{};
    uint8_t ctrl1_ = 0;
    uint8_t ctrl2_ = 0;
    int block512_ = 0;
    bool videoSwitch_ = false;   // U24: MCP bit 6, or a CPU write to VRAM
    pom2::Hd6845Crtc crtc_;
};

#endif // POM2_VIDEX_ULTRATERM_CARD_H
