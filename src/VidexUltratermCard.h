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
//             [B] Mirrors: UltraTerm manual App. Y § Y.1 (page image), the
//             schematic; [D] izapple2 :104-146 @ 9d8aafa5 mirrors, MAME
//             :258-315 @ b2a182f0b7 does not (not followed).
//             [B] Block latch on READS: App. Y § Y.4 (page image), silent on
//             writes; [F] the write latch: the PAL equations or a card.
//             READS of $C0n2/$C0n3 return control 1/2: [D] MAME :267-277 @
//             mame0289 and izapple2 :127-138 @ 9d8aafa5, against [B] manual
//             p. 8-9 (page image), "the data byte that you read has no
//             significance". Open; settled by a read of $C0n2 on a real card
//             (or the Videx1/2 PAL equations).
//             Trap: ch. 8 p. 8-10 prints MCP bit 4 the wrong way round; [B]
//             App. F p. F.3 (page image) has 1 = 256-byte pages.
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
// Every quotation, conflict and lead behind the summaries of this comment:
// Detail: docs/dev/card-ultraterm.md § VidexUltratermCard: evidence for the registers, the video switch, the DIP switches and the ninth dot
//
// MCP (control 1): bit 7 firmware page at $CC00, bit 6 the video switch
// (the card's picture on the monitor — `ownsScreen`), bit 5 the 28.7595 MHz
// clock, bit 4 256-byte pages (else Videoterm 512-byte blocks), bits 0-3 the
// page. RESET clears bits 7-4: Apple video, Videoterm mode.
// The video switch is a flip-flop of its own: loaded from bit 6 by a write of
// control 1, SET by a CPU write to video RAM, cleared by RESET.
// [B] Schematic (U24). [F] That only a CPU write sets it is read from what the
//     net drives. A write that releases the window ($CFE0-$CFFF) is left out:
//     [C] the card's own SHUTUP routine ($CB1E, listing p. F.19) is STA $CFFF,
//     and every other card's release would bring the picture back.
//     Settled by: the PAL equations or a card.
// The window is released by $CFE0-$CFFF, not $CFFF alone (releasesC800At).
// [B] Schematic (page image): A2-A4 reach no bus decoder; App. Y § Y.2 (page
//     image): bank 2 overlays "$CC00 to $CFE0". [C] Two PAL fuse dumps
//     (ult_2a313.jed, ult_251c.jed, RetroBIOS @ 441d4129) hold that term. [F]
//     A0 or A1 joined to it. Settled by: reads of $CFE0 and $CFFE on a card.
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
// [B] UltraTerm manual § 5.d, pp. 5-6/5-7 (page image): switches 1-3 RIGHT, 4
//     LEFT; schematic: that position reads $20.
// [D] MAME a2ultraterm.cpp:71 @ mame0289 `CT2_USEDIPS`: bit 7 selects them
//     (but it then draws plain text, not followed). [C] Both firmware images
//     need it: in every mode they write control 2 = $80 or $84 (table at
//     +$9B5), and store INVERSE characters with bit 7 set.
// [B] Schematic: D6 goes nowhere, so manual p. 8-11's "bit 6 = the character
//     set of the bit-7 characters" is wrong; Videx's OEM Programming
//     Guidelines (Jan. 1984) PDF p. 5: bits 6 and 3 "Unused".
// [F] App. Y § Y.5 (page image) loads the switches into this register at
//     RESET; the schematic does not, and POM2, as MAME, keeps control 2.
//     Settled by the PAL equations or a card.
//
// Glyph dots: bits 7..0, then a ninth dot that is OFF except for the
// line-drawing and block-graphics codes $00-$1F (VRAM bit 7 ignored), where
// bit 0 is repeated so those glyphs join cell to cell.
// [B] Manual App. Y § Y.5 (PDF p. 148, page image) and App. B § B.2 p. B-2;
//     schematic (U28, U27, U22). [D] izapple2 cardVidexUltraterm.go:331-336 @
//     9d8aafa5, the rule taken; MAME a2ultraterm.cpp @ b2a182f0b7 repeats bit
//     0 for EVERY glyph: do not "align" on it.
// The cursor inverts its cell, ninth dot included; over an inverse cell it
// shows the character normal. [B] Schematic (an XOR, U26); [D] izapple2
// inverts too; MAME paints `data = 0xFF`, not followed. Lowlight is 3/4 of
// highlight: [B] schematic, computed, 0.73 above black with typical TTL
// levels, 0.58-0.85 over the parts' range ([D] izapple2 has 3/4).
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
    // Side-effect-free view for the debugger: without it the stepper reads
    // $00 here and F8 over a call into this ROM runs away.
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
