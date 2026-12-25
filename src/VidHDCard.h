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

// VidHDCard — Blue Shift's VidHD (2018) as a //e video card, catalog key
// `vidhd`: the Apple IIgs Super Hi-Res modes (320 × 200 and 640 × 200, 16
// palettes of 16 colours out of 4096) on a machine with no IIgs in it, the
// IIgs text and border colours, and the card's own Control Panel choices.
// Began as a port of AppleWin's partial model (source/VidHD.cpp + the SHR
// scanner in source/NTSC.cpp `updateScreenSHR`, :1866-1895 @ d3c98bae); no
// MAME device exists. DEV.md § VidHD has the register table with a grade
// per bit, and the questions for a card owner.
//
// Sources, by grade (quotations below are exact):
//   [B] VidHD Manual 1.2 (Blue Shift: B. Wiser, J. Brooks, 2023; a digital
//       PDF, text read and pp. 3-6 checked on the page images) and Manual
//       1.1 (2019, firmware 1.15) — the registers (p. 6), the Control Panel
//       (pp. 3-4).
//   [B] J. Brooks (the card's designer), comp.sys.apple2, "VidHD: New 1080p
//       HDMI video card for the AppleII", 2018-07-24/25 — the PROTOTYPE:
//       "draws one 'beam position' into the HDMI frame buffer every 980ns
//       bus cycle"; "expands the border width from 6 bus cycles to 10";
//       "scales 200-line AppleII video to 1000 lines, with 40-line borders
//       top & btm".
//   [C] The card's published firmware 1.15 (`usr/bin/vidhd`, an aarch64
//       Linux program, sha256 94c25a87…c26dbd, from the initramfs of
//       callapple.org's VidHD-1.15-20190215.img), read for its behaviour
//       only — nothing of it is in POM2 but the small values cited (a colour
//       table, a power-on byte). Addresses below are VIRTUAL ("va"); a
//       .text/.rodata file offset is va − 0x400000, a .data one
//       va − 0x410000. The $C0xx decoder is a 256-entry halfword jump table
//       at va 0x4133bc (handler = 0x411ecc + 4 × entry).
//   [E] KansasFest 2022, "Craft: Mouse Text Explorer" slides — the text
//       colour is "single color ... without scanline tricks (same as a
//       stock Apple IIgs)": with them, more.
//   [D] AppleWin VidHD.cpp @ d3c98bae; SuperDuperDisplay @ b49a4916.
//
// What the card is, at the level POM2 models:
//
//   • A detection signature. AppleWin `VidHDCard::IORead` (VidHD.cpp:69-79
//     @ d3c98bae): READS of $Cn00 / $Cn01 / $Cn02 answer $24 $EA $4C — bytes
//     its slot pages carry ([C] firmware 1.15's PSoC image) — and every other device-select
//     access is an unclaimed read (`IO_Null`, the floating bus).
//   • Eight registers latched off the motherboard bus, WRITE-ONLY — the card
//     has no read-back ("VidHD has no support for reading the IIgs video
//     registers", AppleWin VidHD.cpp:81). [B] Manual p. 6 "Display
//     Registers": "$C021: Monochrome display mode", "$C022: Text
//     Foreground/Background Color", "$C029: SHR display modes and DHGR
//     Monochrome mode", "$C02B: Language select and 50/60 Hz control",
//     "$C034: Border Color", "$C068: Controls Page 1 & 2 display and
//     Main/Aux video memory write enable", "$C06E: Pause VidHD in Slots
//     1-7. One bit per slot with bit 0 always set"; and $C035 SHADOW
//     ([D] AppleWin VidHD.cpp:94-98; [C] Total Replay a2-4am/4cade
//     @ be5ce928 `ui.attract.shr.a` writes it for the card). The motherboard
//     keeps its own meaning for every one of them: $C02x still toggles the
//     cassette output, $C03x still clicks the speaker, $C06x stores do
//     nothing. POM2 delivers them through
//     `SlotPeripheral::onVideoSoftSwitchWrite` (Memory::softSwitchAccess,
//     inside branches that address already takes — no hot-path test).
//   • A bus RESET clears NEWVIDEO (AppleWin VidHD.cpp:58-62), so Ctrl-Reset
//     gives the Apple's own picture back.
//   • Super Hi-Res is ON while NEWVIDEO bit 7 is set, whatever TEXT, MIXED
//     or AN0 say (shrEnabled has the two readings). The picture is read from
//     the //e's AUXILIARY RAM at $2000-$9FFF, which is where a IIgs's bank
//     $E1 shadows from: on a //e the card watches the aux writes go by.
//     Layout, per NTSC.cpp:905-912 + :1872-1887:
//         pixels   $2000 + 160·y   (y = 0..199)
//         SCB      $9D00 + y       bit 7 = 640 mode, bit 5 = colour fill,
//                                  bits 3-0 = palette
//         palettes $9E00 + 32·p    16 little-endian words $0RGB
//     320 mode: high nibble first, each dot two output pixels; with fill,
//     index 0 repeats the previous dot's colour. 640 mode: four 2-bit dots
//     per byte, MSB pair first, each from its own quarter of the palette —
//     offsets 8, 12, 0, 4 ([B] Apple IIgs Hardware Reference p. 96; [D] MAME
//     apple2video.cpp @ e1479b7a reads 0, 4, 8, 12, same at mame0289
//     :1055-1064 — the book wins, do not align).
//
// The picture is 640 × 1000: each SHR line on five rows, as the card scales
// "200-line AppleII video to 1000 lines" ([B] Brooks 2018). The fifth row
// is the scan-line GAP, at the brightness Show Scan-lines chooses
// (VidHDPreferences.h). It is read from the aux bank the CPU currently has
// selected — the one RAMWRT and 80STORE write, i.e. the RamWorks bank in use
// (AppleWin `MemGetAuxPtr` reads `memaux`, the active bank). The card
// reaches that RAM through the bus (`SlotPeripheral::busAuxRam`), so it
// needs no Memory dependency and Apple2Display links nothing new
// (CardVideoSource.h).
//
// The text colours: SCREENCOLOR's high nibble is the text, its low nibble
// the background; BORDERCOLOR's low nibble the border, a band around the
// picture in the screen window (MainWindow_Screen.cpp). What backs that:
//   [B] Manual 1.2 p. 6 (above) and p. 4 "Screen Colors": "The color
//       selection also works on the Apple II and Apple IIe, even though
//       those Apple II models don't normally allow color options for text
//       modes." Manual 1.1 (2019, firmware 1.15) lists the same registers.
//   [B] J. Brooks, comp.sys.apple2, "VidHD - Saving Parameters?",
//       2019-10-17: on a IIe, "write a little startup program ... which
//       pokes the desired settings into $C0xx for text color, border,
//       language font, etc."
//   [C] a2stuff/prodos-drivers `textcolors` README @ f7405756 — software
//       that relies on it.
//   [D] AppleWin VidHD.cpp:29-31 @ d3c98bae — "Not supported yet: ... IIgs
//       SCREEN & BORDER COLOR"; izapple2 cardVidHD.go:44-49 @ 9d8aafa5 — not
//       implemented either. A gap in their models, not a counter-reading.
//   [C] The SHADES are the firmware's (colourTable): `ColorIndex_ColorTable_GS`
//       in firmware 1.15, 18 ARGB1555 words — the sixteen IIgs colours, then
//       Green P31 and Amber P3, the Control Panel's two phosphor choices;
//       `ColorIndex_ColorTable_GS_GRAY` the same in grey for HDTV Black &
//       White. [C] The Control Panel writes Text / Background / Border into
//       the same register image a guest's $C022 / $C034 write lands in
//       (`Video_Report`, va 0x409844, 0x409b18, 0x409a50 — earlier POM2
//       comments called these "file offsets"; they are virtual addresses),
//       the border as (reg & $F0) | index. [C] A guest's $C022 (case va
//       0x412230): text = `ColorIndex_ColorTable_GS`[D >> 4], background =
//       [D & 15] (the table at va 0x4264f8, via [sp+0x80]), `..._GS_GRAY` in
//       HDTV Black & White (va 0x412634); $C034 (case va 0x4120d4): border
//       = [D & 15]. [F] The 5-to-8-bit expansion of each component (bit
//       replication) is POM2's: the firmware hands an ARGB1555 framebuffer
//       to the Allwinner H5's display engine (DE2.0) and never widens it
//       itself (e.g. va 0x40c850) — the engine may shift instead (at most 7
//       levels darker). Settled by: the DE2.0 spec's UI-channel input-format
//       section. Until 2026-12-05 POM2 used Apple TN IIgs #63's master
//       colours ([B] for the IIgs only).
//   [C]+[B] $C022 and $C034 are followed ALONG THE BEAM, one value per
//       scan line (the value in force when the beam reaches the line's first
//       visible byte): the card draws "one 'beam position' ... every 980ns
//       bus cycle" ([B] Brooks 2018), and the KansasFest 2022 slides call
//       one colour the limit "without scanline tricks". [F] Inside a line
//       the card may change colour at the byte; POM2 does not.
//   [F] The MIXED band tinted like full-screen text: the manual says only
//       "text graphics modes"; assumed from the IIgs the card copies ([D]
//       MAME apple2video.cpp:788-793, :1208-1210 @ mame0289).
// These colours exist on the card's HDMI output only; POM2's one screen
// stands for that monitor while the card is plugged.
//
// The pause ($C06E): [C] firmware 1.15 `Video_Simulate` (va 0x411954 /
// 0x411d1c / 0x411960 — virtual addresses, not the "file offsets" earlier
// comments called them): a write with bit 0 set stores the mask, one with bit
// 0 clear is ignored; while bit n (n = the card's own slot) is set the card
// ignores every bus access — its picture and its copy of video memory freeze,
// and a RESET packet too (the pause test runs first, va 0x411960) — until a
// write clears that bit ($01). The mask powers up at $01 (va 0x41132c). POM2 freezes the whole picture (holdsPicture) and ignores
// the card's own registers; [F] it does not model the card's COPY of video
// memory, so at resume the picture shows RAM as it is, where the card would
// show its stale copy until the bytes are rewritten.
//
// NOT modelled (DEV.md § VidHD, docs/backlog/display.md): SHADOW's meaning;
// $C068's and $C02B's (latched, a session carries them, nothing acts on
// them — [C] firmware 1.15: $C068 case va 0x411f58, bit 6 PAGE2, bit 5
// RAMRD, bit 4 RAMWRT, the IIgs STATEREG order; $C02B case va 0x4121bc, bit
// 4 = 312 / 262 lines, bits 7-5 the language font when bit 3 is set); the
// card's text firmware and its extended text modes (80×45, 120×67, 240×135;
// NEWVIDEO bits 1-4, va 0x409250); SHR raster effects (an SCB or palette
// change mid-frame shows next frame); the ][ / ][+ aux mirror — the card is
// offered on //e-class profiles only. Two firmware readings POM2 does not
// follow, both resting on what the PSoC's packet type bit 3 means (read, by
// the $C01F and $C00C/$C00D cases): [C] the $C022 / $C029 / $C02B / $C034 /
// $C035 / $C068 cases check no read flag, so a READ there would latch the
// floating bus ($C021 and $C06E take writes only); [C] aux $2000-$9FFF
// writes are stored remapped only while NEWVIDEO bit 6 or 7 is set (va
// 0x411b7c-0x411ba8), where POM2 reads aux as linear whatever the flag was.
// Settled by: LDA $C029 on a //e with a VidHD; the renderer side traced.

#ifndef POM2_VIDHD_CARD_H
#define POM2_VIDHD_CARD_H

#include "CardVideoSource.h"
#include "SlotPeripheral.h"
#include "VidHDPreferences.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <deque>
#include <vector>

class VidHDCard : public SlotPeripheral, public pom2::CardVideoSource
{
public:
    static constexpr int kShrLines       = 200;
    static constexpr int kRowsPerLine    = 5;   ///< [B] Brooks 2018: 200 lines → 1000
    static constexpr int kPictureWidth   = 640;
    static constexpr int kPictureHeight  = kRowsPerLine * kShrLines;
    static constexpr uint16_t kPixelBase   = 0x2000;   ///< [D] AppleWin NTSC.cpp:911 @ d3c98bae
    static constexpr uint16_t kBytesPerLine = 160;
    static constexpr uint16_t kScbBase     = 0x9D00;   ///< [D] NTSC.cpp:1879 @ d3c98bae
    static constexpr uint16_t kPaletteBase = 0x9E00;   ///< [D] NTSC.cpp:1887 @ d3c98bae
    /// Control Panel text colours past the sixteen IIgs numbers.
    static constexpr uint8_t kGreenP31 = 16, kAmberP3 = 17;
    static constexpr uint8_t kNoPanelText = 0xFF;

    explicit VidHDCard(int slot) : slot_(slot) {}

    int getSlot() const { return slot_; }

    /// The 64 KB the picture is read from, for a card with no bus (tests).
    /// Plugged into a Memory-backed bus, the card uses the bus's aux RAM and
    /// this override stays null.
    void setAuxRamOverride(const uint8_t* aux) { auxOverride_ = aux; }

    // ── Registers (debug panels, tests) ─────────────────────────────────
    uint8_t screenColor() const { return screenColor_; }   // $C022
    uint8_t newVideo()    const { return newVideo_; }      // $C029
    uint8_t borderColor() const { return borderColor_; }   // $C034
    uint8_t shadow()      const { return shadow_; }        // $C035
    uint8_t monoColor()   const { return monoColor_; }     // $C021
    uint8_t langSel()     const { return langSel_; }       // $C02B
    uint8_t stateReg()    const { return stateReg_; }      // $C068
    uint8_t pauseMask()   const { return pauseMask_; }     // $C06E
    /// $C06E bit n, n the card's own slot ([C] firmware 1.15, header).
    bool paused() const { return slot_ >= 1 && slot_ <= 7 && ((pauseMask_ >> slot_) & 1u); }
    /// Super Hi-Res on: NEWVIDEO bit 7.
    /// [B] for the IIgs: Apple IIgs Hardware Reference p. 90, NEWVIDEO bit 7
    ///     "1 = Super Hi-Res", and "when this bit is 1, bit 6 is overridden"
    ///     (linear video memory forced). The card enables "IIGS display
    ///     registers" ([B] manual p. 6); [D] SuperDuperDisplay
    ///     MemoryManager.cpp @ b49a4916 takes bit 7 alone too.
    /// [D] AppleWin VidHD.h @ d3c98bae `IsSHR` asks bits 7 AND 6 — POM2 did
    ///     the same until 2026-12-05. No program known writes one without the
    ///     other ($C1 everywhere: Total Replay @ be5ce928 `fx.shr.fadein.a`,
    ///     `ui.attract.shr.a`), so the two readings differ only for $81.
    /// [C] Firmware 1.15 takes bit 7 alone too: the $C029 case (va
    ///     0x4121ec) stores bit 7 as the SHR flag, bit 6 OR bit 7 as the
    ///     linear flag, bit 5 as DHGR mono, bits 1-4 as the extended text
    ///     mode; the mode select (va 0x409268) enters SHR on the flag alone —
    ///     after the extended text modes (bits 1-4 = 1-3), which POM2 does not
    ///     model. So $81 is SHR on the card.
    bool shrEnabled() const { return (newVideo_ & 0x80) != 0; }
    /// NEWVIDEO bit 5: DHGR in black and white, 560 × 192 ([B] manual p. 6
    /// names the mode; [B] for the IIgs, HW Ref p. 90: "Double Hi-Res
    /// graphics is displayed in black-and-white (560 by 192)").
    bool dhgrMonochrome() const { return (newVideo_ & 0x20) != 0; }

    // ── The Control Panel (MainWindow_VidHD.cpp) ────────────────────────
    /// The host preferences (VidHDPreferences.h). Not machine state: not
    /// saved, not in the replay witness; the composer sets them at plug.
    void setPreferences(const pom2::vidhd::Preferences& p) { prefs_ = p; }
    const pom2::vidhd::Preferences& preferences() const { return prefs_; }
    /// Text colour 0-17 as the panel shows it: a phosphor (16, 17) the panel
    /// chose, else SCREENCOLOR's high nibble.
    int  panelTextColour() const { return panelText_ != kNoPanelText ? panelText_ : screenColor_ >> 4; }
    /// The panel's three Screen Colors, written as the card's panel writes
    /// them ([C] firmware 1.15 `Video_Report`): into SCREENCOLOR and
    /// BORDERCOLOR, the same image a program's $C022 / $C034 lands in. A
    /// phosphor cannot be a nibble: the panel keeps its own index, and a
    /// program's next $C022 replaces it. A host action, outside the beam:
    /// the frame's beam record restarts from the new values.
    void setPanelTextColour(int index);
    void setPanelBackground(int index);
    void setPanelBorder(int index);

    /// The card's colour `index` (0-17) as 0xAABBGGRR: the firmware's table
    /// (header). `grey`: its HDTV Black & White twin.
    static uint32_t colourTable(int index, bool grey = false);
    /// The sixteen IIgs colour numbers, as the card shows them.
    static uint32_t iigsColour(uint8_t index) { return colourTable(index & 0x0F); }
    /// Lo-res in the card's IIGS Video Mode: the same sixteen.
    static const uint32_t* iigsLoResPalette();

    /// $0RGB little-endian word → 0xAABBGGRR, each 4-bit component × 17
    /// (pom2gs VGC.cpp `rgb12`).
    static uint32_t rgb12(uint8_t lo, uint8_t hi)
    {
        const uint32_t r = (hi & 0x0Fu) * 17u;
        const uint32_t g = ((lo >> 4) & 0x0Fu) * 17u;
        const uint32_t b = (lo & 0x0Fu) * 17u;
        return 0xFF000000u | (b << 16) | (g << 8) | r;
    }

    // ─── SlotPeripheral ─────────────────────────────────────────────────
    std::string_view name() const override { return "VidHD"; }
    uint8_t deviceSelectRead(uint8_t /*low4*/) override { return openBus(); }
    uint8_t slotRomRead(uint8_t low8) override;
    bool peekSlotRom(uint8_t low8, uint8_t& out) const override;
    void    onVideoSoftSwitchWrite(uint16_t addr, uint8_t value) override;
    /// [D] AppleWin VidHD.cpp:58-62 @ d3c98bae: a bus RESET clears NEWVIDEO
    /// — what POM2 does, and all it does.
    /// [C] Firmware 1.15 reads otherwise: a bus packet whose type bits
    /// (type & $87) are 0 runs a reset routine (dispatch va 0x411974 →
    /// 0x411d00 → bl 0x40a370; once per run of such packets, va
    /// 0x40a370-0x40a388; the same routine runs at start-up, va 0x4114b0).
    /// It (va 0x40a38c-0x40a47c) clears NEWVIDEO's fields and $C021's flag (va 0x40a3ec: with them
    /// both of the panel's "Monochrome" choices), $C02B's language, the display switch
    /// images and $C036's; sets the text to GS[15] on GS[0] (the $C022 image
    /// to $F0, so a panel phosphor is lost), the border to black, sixteen
    /// palette words to $8000; keeps the $C06E pause, the Video Mode, the scan-lines and the 50/60
    /// Hz bit. A paused card ignores it (va 0x411960). [B] VidHD Manual 1.2, Firmware History,
    /// 1.15 item 4: "Fixed a bug which caused Ctrl-Reset on PAL machines to
    /// incorrectly switch VidHD to 60 Hz mode" — the card does act on
    /// Ctrl-Reset, and keeps the rate, as the routine does.
    /// [F] That a type-0 packet IS the bus /RESET: the packet format is the
    /// card's PSoC 5 program (`CreatorProgramBytes_dat`, va 0x426898), not
    /// read. POM2 keeps the colours until that is settled (owner's call).
    /// Settled by: Ctrl-Reset on a //e with a VidHD after POKE 49186,214
    /// (and with a Control Panel phosphor). A paused card ignores the packet
    /// (the pause test runs first, va 0x411960), so NEWVIDEO survives it.
    void    onReset() override { if (!paused()) newVideo_ = 0; }
    /// A power-off loses everything — "VidHD keeps its Control Panel
    /// settings only for the current session" ([B] manual p. 3) — so the
    /// colours come back white on black, black border (bug hunt 2026-11-18:
    /// a text theme followed the next boot for good).
    void    onPowerCycle() override;
    /// A rewind or a snapshot load: the beam record belongs to a timeline
    /// that is gone.
    void    onTimeJump() override { restartBeamRecord(); }
    void    appendSnapshotState(std::vector<uint8_t>& out) const override;
    void    loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The latched registers and the panel's phosphor — the whole blob. The
    /// card has no read-back, but they choose the picture, they change only
    /// on the guest's own stores (or the user's panel) and a restore puts
    /// them back exactly: a replay that latched others would land on a
    /// screen the machine never showed.
    void    appendReplayWitness(std::vector<uint8_t>& out) const override
    {
        appendSnapshotState(out);
    }
    /// The `VDHD` v2 blob (the four IIgs registers) a session saved before
    /// v3 — SessionCards accepts a record in that form as canonical.
    static bool isVersion2Blob(const uint8_t* data, std::size_t len);
    void appendVersion2Blob(std::vector<uint8_t>& out) const;

    // ─── pom2::CardVideoSource ───────────────────────────────────────────
    bool ownsScreen(bool /*textMode*/, bool /*an0*/) const override
    {
        return shrEnabled() && auxRam() != nullptr;
    }
    /// SHR off: the card's HDMI carries the Apple's modes (the firmware's
    /// mode select, VidHDPreferences.h), so "Card video" shows those.
    bool hasOwnPictureNow() const override
    {
        return shrEnabled() && auxRam() != nullptr;
    }
    int  pictureWidth()  const override { return kPictureWidth; }
    int  pictureHeight() const override { return kPictureHeight; }
    void paintPicture(uint32_t* dst, uint32_t lit, uint32_t dark,
                      uint64_t emuCycles, double cpuHz) const override;
    bool textColours(uint32_t& fg, uint32_t& bg) const override
    {
        return textColoursAt(kLatestFrame, 0, fg, bg);
    }
    bool textColoursAt(uint64_t frameStart, int line, uint32_t& fg, uint32_t& bg) const override;
    /// BORDERCOLOR's low nibble in the card's colours; 0 (black, the
    /// power-on value) is "none", so a machine nobody themed looks as it did.
    uint32_t borderColour() const override { return borderColourAt(kLatestFrame, 0); }
    uint32_t borderColourAt(uint64_t frameStart, int line) const override;
    BorderGeometry borderGeometry(bool cardPicture) const override;
    bool holdsPicture() const override { return paused(); }
    uint64_t pictureEpoch() const override { return pictureEpoch_; }
    AppleModeRules appleModeRules() const override;

private:
    static uint64_t nextPictureEpoch();
    uint64_t pictureEpoch_ = nextPictureEpoch();
    int slot_;
    const uint8_t* auxOverride_ = nullptr;
    uint8_t screenColor_ = 0xF0;   // $C022: white text on black
    uint8_t newVideo_    = 0;      // $C029
    uint8_t borderColor_ = 0;      // $C034
    uint8_t shadow_      = 0;      // $C035
    uint8_t monoColor_   = 0;      // $C021
    uint8_t langSel_     = 0;      // $C02B
    uint8_t stateReg_    = 0;      // $C068
    uint8_t pauseMask_   = 0x01;   // $C06E ([C] powers up at $01)
    uint8_t panelText_   = kNoPanelText;   // 16 / 17: a phosphor the panel chose
    pom2::vidhd::Preferences prefs_;

    // The beam record: each $C022 / $C034 store, at its beam cycle, over the
    // last few frames; the values before the oldest kept store in `base*`.
    // Written by the CPU thread inside a bus access and read by render(),
    // both under stateMutex. Not saved: a restore restarts it from the
    // restored registers, as Memory's soft-switch log restarts.
    struct Store { uint64_t cycle; uint8_t value; };
    std::deque<Store> screenLog_, borderLog_;
    uint8_t baseScreen_ = 0xF0, baseBorder_ = 0, basePanelText_ = kNoPanelText;
    void restartBeamRecord();
    void restartScreenRecord();
    void restartBorderRecord();
    void record(std::deque<Store>& log, uint8_t& base, uint8_t value);
    /// SCREENCOLOR (and whether the panel's phosphor still holds) / the
    /// BORDERCOLOR in force for `line` of the frame starting at `frameStart`.
    void screenAt(uint64_t frameStart, int line, uint8_t& screen, uint8_t& panelText) const;
    uint8_t borderAt(uint64_t frameStart, int line) const;
    bool grey() const { return pom2::vidhd::drawsGrey(prefs_.videoMode); }

    const uint8_t* auxRam() const
    {
        return auxOverride_ ? auxOverride_ : busAuxRam();
    }
};

#endif // POM2_VIDHD_CARD_H
