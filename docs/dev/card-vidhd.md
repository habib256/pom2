# VidHD card (Super Hi-Res)

What does POM2's VidHD do with each register, how does it draw, and what is known or guessed about the real card?

Files: `src/VidHDCard.h/.cpp`, `src/VidHDShrRow.h` (line painter), `src/VidHDPreferences.h` (Control Panel rules), `src/VidHD_ImGui.h/.cpp`, `src/MainWindow_VidHD.cpp` (panel), `src/CardVideoSource.h` (the display seam).

Catalog key `vidhd`, label "VidHD (Super Hi-Res)". Blue Shift's VidHD shows the
Apple IIgs Super Hi-Res modes on a //e; it adds no 65816 and no Toolbox, so this
is a **display** extension and nothing more. No ROM. No MAME device exists: the
base is AppleWin's partial model (`source/VidHD.cpp`, the SHR scanner in
`source/NTSC.cpp` :905-912 + :1866-1895, the `IOWrite_C02x` / `IOWrite_C03x`
hooks in `source/Memory.cpp` :622-650, all @ d3c98bae), with the line painter
from pom2gs's VGC (`drawShrLine`, `rgb12`).

**Where.** Any slot 1-7 of a //e-class profile with slots.
`SlotConfigurationCoordinator::resolve` drops a saved `vidhd` on a ][ / ][+
(AppleWin mirrors the paging switches into a card-side aux RAM there; POM2 does
not: DISPLAY-017) and on the //c family (no slots), keeping the key as it does
for the Videoterm on a //e; the picker greys it out and `--slot` refuses it.

## Sources

| Grade | Source |
|---|---|
| [B] | VidHD Manual 1.2 (2023) and 1.1 (2019, firmware 1.15): the registers (p. 6), the Control Panel (pp. 3-4) |
| [B] | John Brooks, comp.sys.apple2, 2018-07-24/25, on the *prototype*: one beam position drawn per 980 ns bus cycle, borders "from 6 bus cycles to 10", 200 lines scaled to 1000 with 40-line borders top and bottom |
| [C] | The card's published firmware 1.15 (`usr/bin/vidhd`, an aarch64 Linux program, sha256 94c25a87…c26dbd), read for behaviour only |
| [E] | KansasFest 2022 slides ("single color ... without scanline tricks") |
| [C] | Total Replay (a2-4am/4cade @ be5ce928), software that uses the card |
| [D] | AppleWin @ d3c98bae, SuperDuperDisplay @ b49a4916, izapple2 @ 9d8aafa5 |

POM2 copies no code from the firmware, only the small values cited below (two
colour tables, a power-on byte, a mask table), each with its symbol and address.
Code addresses are **virtual** ("va"): a .text/.rodata file offset is
va − 0x400000, a .data one va − 0x410000. The `$C0xx` decoder is a halfword jump
table at va 0x4133bc.

## Bus

**Slot page.** Reads of `$Cn00/01/02` answer `$24 $EA $4C` (AppleWin `IORead`,
bytes from the card's firmware); `InitializeIO` registers this as `IOReadCx`, not
`IOReadC0` (`Memory.h` `RegisterIoHandler`, AppleWin `VidHD.cpp:64-67`
@ d3c98bae, the same file as at `6c579da5bd94`). Other slot-ROM bytes and every
`$C0nX` read return the floating bus; no `$C800` window is claimed. On a //e,
slot 3 detection requires external slot ROM selected (`$C00B`).

[C] `$Cn05` holds `$38` and `$2C` is at `$Cn19`: firmware 1.15's PSoC image
(`CreatorProgramBytes_dat`) carries seven whole slot pages (flash $3D48-$4447)
and copies them to its image of `$C100-$C7FF`. hdtelnet and davex test `$2C`.
POM2 answers neither (floating bus): the page's entries all jump to `$CnC0`,
which is `EA EA 60` until the card's DMA replaces it.

**Registers** are **not** in the slot: the card latches motherboard WRITES, and
has no read-back. `Memory::softSwitchAccess` forwards them through
`SlotBus::broadcastVideoSwitchWrite` → `onVideoSoftSwitchWrite` (the Chat Mauve's
channel) from branches those addresses already take (`$C02x`, `$C03x`, the
`$C06x` store branch): one more test there, nothing on the RAM path (PERFORMANCE
§§ 8.2/8.5). The
motherboard's own meaning survives every one: `$C02x` still toggles the cassette
output (ROMBANK on a //c), `$C03x` still clicks the speaker, a `$C06x` store
still does nothing.

| Register | What the card does with it in POM2 | Grade, source |
|---|---|---|
| `$C021` MONOCOLOR | latched; bit 7 = the panel's "Monochrome: Hi-Res and DHGR" (HGR and DHGR in white on black; in IIGS Video Mode lo-res leaves the card's table); SHR and the text untouched. Grey is the Video Mode's alone | [B] manual p. 6 "Monochrome display mode"; [C] firmware 1.15: the `$C021` case (va 0x412268, writes only) and the panel's choice (va 0x409a14) set one flag, which makes HGR mode 6 and DHGR mode 8 (va 0x4092f0-0x40931c) and is never read for SHR. Against it, greying the picture: [D] SuperDuperDisplay @ b49a4916; the IIgs's colour-off bit, [B] HW Ref p. 82. [F] white or the text colour |
| `$C022` SCREENCOLOR | high nibble text, low nibble background, on the Apple's text, line by line | [B] manual pp. 4, 6; [B] Brooks 2019-10-17; [C] prodos-drivers `textcolors` @ f7405756 |
| `$C029` NEWVIDEO bit 7 | Super Hi-Res on (bit 7 alone) | [B] IIgs HW Ref p. 90 ("bit 6 is overridden"); [C] firmware 1.15 `$C029` case va 0x4121ec, mode select va 0x409268; [D] SuperDuperDisplay bit 7; [D] AppleWin `IsSHR` asks bits 7 AND 6 (below) |
| `$C029` bit 5 | DHGR in black and white, 560 × 192 | [B] manual p. 6 "DHGR Monochrome mode"; [B] IIgs HW Ref p. 90 for the meaning; [F] white rather than the text colour |
| `$C029` bit 6 | ignored (SHR memory is always linear here) | [B] IIgs: forced by bit 7; [C] the card stores aux `$2000-$9FFF` writes remapped only while bit 6 or 7 is set (va 0x411b7c), so a picture written with both clear would not be linear on the card (renderer side not traced) |
| `$C02B` | latched, in a session; nothing acts on it | [B] manual p. 6 "Language select and 50/60 Hz control"; [C] va 0x4121bc: bit 4 = 312 / 262 lines, bits 7-5 the font when bit 3 is set; plan: DISPLAY-018 |
| `$C034` BORDERCOLOR | low nibble = the border, line by line | [B] manual p. 6 |
| `$C035` SHADOW | latched, no meaning | [D] AppleWin; [C] Total Replay writes it for the card ("a random SHADOW value ... crashes hard") |
| `$C068` | latched, in a session; nothing acts on it | [B] manual p. 6 "Controls Page 1 & 2 display and Main/Aux video memory write enable"; [C] va 0x411f58: bit 6 PAGE2, bit 5 RAMRD, bit 4 RAMWRT (the IIgs STATEREG order) |
| `$C06E` | pause (below) | [B] manual p. 6; [C] firmware `Video_Simulate` |

**SHR enable: bit 7, or bits 7 and 6?** The card enables "IIGS display registers"
(manual p. 6), so POM2 takes the IIgs rule: bit 7 turns SHR on and overrides
bit 6. SuperDuperDisplay follows it; AppleWin requires both bits; the two differ
only for `$81`, and every program known writes `$C1` (Total Replay
`fx.shr.fadein.a`, `ui.attract.shr.a`: `$41` then `$C1`, `$01` to leave). [C]
Firmware 1.15 takes bit 7 alone too (va 0x4121ec / 0x409268), after its extended
text modes (NEWVIDEO bits 1-4 = 1-3, not modelled).

**Reset.** A bus RESET clears NEWVIDEO (AppleWin `VidHD.cpp:58-62` @ d3c98bae)
and nothing else in POM2. [C] Firmware 1.15 reads more: a type-0 bus packet runs
a reset routine (va 0x40a370) that also clears `$C02B`'s language and `$C021`'s
flag, and sets the text to white on black (a panel phosphor lost) and a black
border, keeping the pause, the Video Mode, the scan-lines and the 50/60 Hz bit; a
paused card ignores it. [B] The manual's firmware history (1.15, item 4: a
Ctrl-Reset on a PAL machine no longer switches the card to 60 Hz) shows the card
acts on Ctrl-Reset. [F] That a type-0 packet is /RESET (the PSoC program is not
read): POM2 keeps the colours and `$C021` until a Ctrl-Reset on a card after
`POKE 49186,214` settles it. A power-off forgets everything ("VidHD keeps its
Control Panel settings only for the current session", manual p. 3).

## The pause (`$C06E`)

[C] `Video_Simulate` (va 0x411954, 0x411d1c, 0x411960): a store with bit 0 set
replaces the mask, one with bit 0 clear is ignored; while bit *n* (the card's own
slot) is set, the card ignores every bus access, RESET included, until a store
clears it (`$01`). The mask powers up at `$01` (va 0x41132c).

POM2: `paused()`, the card's own registers ignored, and `holdsPicture()` makes
`Apple2Display::render` keep the whole last frame (card or Apple, border
included), unless the Card Monitor switch holds the screen on the Apple's video.

[F] Not modelled: the card's COPY of video memory, which freezes too; at resume
POM2 shows RAM as it is, the card its stale copy until the bytes are rewritten.
That is what makes two VidHDs show two pictures ("Multiple VidHDs: controlled by
$C06E register", manual p. 3); it needs the card-side memory copy of DISPLAY-017.

A FASTChip //e keeps its configuration index at the same `$C06E` (`FastChip.h`):
a store there reaches the card too, as both sit on one bus ([E] no report found
of the pair; a FASTChip index with bit 0 and the card's slot bit set pauses it).

## Super Hi-Res picture

While SHR is on, `ownsScreen()` holds whatever TEXT / MIXED / AN0 say, through
the same `CardVideoSource` seam as the Videoterm. 640 × 1000: 200 SHR lines, each
on **five** rows, as the card scales "200-line AppleII video to 1000 lines" ([B]
Brooks 2018); the fifth row is the scan-line gap. Painted whole each frame, not
raster-raced.

| Item | Layout |
|---|---|
| Line *y* | AUX RAM `$2000 + 160·y` (a IIgs shadows bank `$E1` from there) |
| SCB | `$9D00 + y` |
| Palette | `$9E00 + 32·(SCB & $0F)`, 16 little-endian `$0RGB` words, each 4-bit component × 17 |
| SCB bit 7 | 640 mode: four 2-bit dots per byte, MSB pair first, palette quarters **8, 12, 0, 4** ([B] IIgs Hardware Reference p. 96; [D] MAME apple2video.cpp @ e1479b7a reads 0, 4, 8, 12: do not align) |
| otherwise | 320 mode, high nibble first, each dot doubled |
| SCB bit 5 (320) | colour fill: index 0 repeats the previous dot's colour. A fill line starts from MAME's `fillmode_init[SCB & $1F]` (John Brooks's IIgs measurement: entry 2 for palette 0, else entry *n* of palette *n*; grade and MAME revision in `VidHDShrRow.h`), assumed to hold on the VidHD too |

A screen window under 1000 pixels tall minifies the five-row lines: with the CRT
glass pass on it low-passes them (an even dimming); with it off the screen
texture is sampled nearest and some gap rows drop out unevenly.

**Which aux RAM.** The bank the CPU has selected, the one RAMWRT / 80STORE
writes, i.e. the RamWorks bank in use (AppleWin reads `memaux`, the active bank).
`Memory`'s `aux` array *is* that bank in place (a RamWorks switch memcpys into
it), so the pointer is stable: `Memory` installs it on its slot bus
(`SlotBus::setAuxRamRef`) and a plugged card reads it through
`SlotPeripheral::busAuxRam()`. A standalone test card takes `setAuxRamOverride`.

## Colours

[C] The card's own tables: `ColorIndex_ColorTable_GS` (file offset 0x164f8, va
0x4264f8), 18 ARGB1555 words, the sixteen IIgs colour numbers then Green P31 (16)
and Amber P3 (17), the Control Panel's two phosphors; and
`ColorIndex_ColorTable_GS_GRAY` (0x164d0), the same in grey for HDTV Black &
White (it tracks the BT.601 luminance of the first). Widened to 8 bits by bit
replication (`VidHDCard::colourTable`):
`000000 DE0031 00009C DE21DE 007321 525252 2121FF 63ADFF 8C5200 FF6300 ADADAD FF9C8C 10DE00 FFFF00 42FF9C FFFFFF 29FF00 FFAD00`.
Apple TN IIgs #63's master colours are [B] for the IIgs only: not this card's.

[C] The Control Panel writes Text / Background / Border into the same register
image a program's `$C022` / `$C034` lands in (`Video_Report`, va 0x409844,
0x409b18, 0x409a50), the border as `(reg & $F0) | index`. A guest `$C022` (va
0x412230) takes text `GS[D >> 4]` and background `GS[D & 15]`, `..._GS_GRAY` in
HDTV Black & White; `$C034` (va 0x4120d4) the border `GS[D & 15]`.

[F] The 5-to-8 bit widening: the firmware's framebuffer is ARGB1555, widened by
the Allwinner display engine, which may shift instead (up to 7 levels darker).

## Text and border colours along the beam

`$C022` and `$C034` are followed one value per scan line: each store is recorded
at its beam cycle (`SlotBus::videoAccessCycle`, the crystal's clock, so an
accelerator does not move it), and the display asks for the value in force at
each line's first visible byte (hpos 25) of the frame it paints
(`Memory::videoPublishedFrameStart`; "now" on a stopped machine, as the idle
switch override). [B] Brooks 2018 ("draws one 'beam position' ... every 980ns bus
cycle") and [C] the KansasFest 2022 slides (one colour "without scanline tricks
(same as a stock Apple IIgs)"). [F] Inside a line the card can change colour at
the byte; POM2 does not.

The record:
- holds three PAL frames of stores, at most 16384 a register; each register
  evicts old stores from the front of its queue;
- is written by the CPU thread inside the bus access and read by `render()`, both
  under `stateMutex`;
- is **not** saved: a snapshot, rewind or session load restarts it from the
  restored registers (`onTimeJump`, `loadSnapshotState`), as `Memory`'s
  soft-switch log restarts, so the first frame after a restore shows the restored
  colour on every line;
- restarts for a register when the panel changes that register's colour; a
  backwards cycle jump detected on a store rebases both histories from the
  latched registers.

The static-text skip keys on a signature of the 192 lines' pairs
(`Apple2Display::cardTintSignature`); the Beam view (Memory's composite of two
frames) reads the published frame's record.

**Tint.** `tintText` remaps the painters' exact white and black on each run of
lines with one pair (`textTintPass`); a monochrome monitor shows no tint, except
a frame the card itself draws in white on black.

**Border.** Published per line with the picture
(`Apple2Display::cardBorderRows`, its own small lock), painted by
`MainWindow_Screen.cpp`: the top band in line 0's colour, the bottom in the last
line's, the sides in runs. Black is "no border" when every line is black; a black
line among coloured ones is painted black. The monitor artwork and a monochrome
monitor show none, nor the Card Monitor on *Apple video*. When the alternate
video card supplies all the coloured border lines, its geometry is used.

**Border geometry.** [B] Brooks 2018, the prototype: "VidHD expands the border
width from 6 bus cycles to 10. This results in 40 visible Apple II cycles + 20
active border cycles which covers the entire 1920 width", and "40-line borders
top & btm" around 1000 lines. So Wide Borders = Yes is 10 cycles a side for 40 of
picture (`side` 0.25), 40 lines for 1000 (`top` 0.04) under SHR. [F] Wide Borders
= No is taken as the 6 cycles he names; [F] the Apple's 192 lines as 960 HDMI
lines centred in 1080 (60 a side, 0.0625); [F] that firmware 1.15 keeps the
prototype's geometry. The picture itself keeps POM2's aspect mode (the card draws
1280 × 1000).

## Control Panel

Devices ▸ Graphics cards ▸ VidHD Control Panel, available while a VidHD is
plugged. Two kinds of setting (owner's decision of 2026-12-05):

- **Preferences, kept by POM2**: `vidhd_video_mode` hdtv | hdtv_bw | ntsc_pal |
  iigs, `vidhd_monochrome` no | hires_dhgr | dhgr, `vidhd_scanlines` light |
  medium | dark | no, `vidhd_wide_borders`; defaults = the card's "Standards",
  manual p. 3. Host state: not in a session, not in the replay witness; set on
  the card at plug (`SlotCardFactory`, and `plugCardVideoSource` for a card a
  session built).
- **Screen colours: the card's registers**, never persisted by POM2: Text (the
  manual's seventeen: White, the two phosphors, the IIgs colours but Black),
  Background and Border (sixteen). Written as the card's panel writes them, into
  SCREENCOLOR / BORDERCOLOR; a phosphor cannot be a nibble, so the panel's own
  index is kept and a program's next `$C022` replaces it. White on black at
  power-on; in a session (`VDHD` v3).

Preferences act through `CardVideoSource::AppleModeRules`, applied per frame by
`Apple2Display::CardModeScope` (the user's display mode is put back when the
frame is painted; nothing changes without a card):

| Preference | Effect | Grade |
|---|---|---|
| Video Mode HDTV, NTSC/PAL | the Apple's modes in the user's POM2 display mode | [F] the card's own artifact rules are in firmware tables nobody has reversed (`ColorModel_aacolorNTSC/GS/HDTV/Gray`, 64 KB each) |
| Video Mode HDTV Black & White | text and border through the grey table, the SHR picture in its BT.601 luminance, the Apple's graphics as MonoWhite | [B] "Grayscale like a crisp black and white CRT TV" (p. 4); [C] the grey table; [F] the rest |
| Video Mode IIGS | lo-res and double lo-res in the card's sixteen colours, drawn by a colour-table mode (ColorComp4Bit when the user's mode decodes a signal); not while the Hi-Res mono flag is set | [B] "Models ... an Apple IIGS ... on an RGB video monitor" (p. 4); [C] `DrawVideo` va 0x40c7f0-0x40c868 paints lo-res from `ColorIndex_ColorTable_GS`, and leaves it with the flag set (va 0x40c800); [F] HGR/DHGR stay in the user's mode |
| Monochrome DHGR | = NEWVIDEO bit 5: a frame showing DHGR is drawn as MonoWhite | [B] p. 4; [F] a frame that also shows HGR goes white too |
| Monochrome Hi-Res and DHGR | HGR as well: the same flag as `$C021` bit 7, which POM2 ORs with it (on the card a program's `$C021` = 0 also clears the panel's choice) | [B] p. 4; [C] va 0x409a14 |
| Show Scan-lines | the gap row of each SHR line at 75 / 50 / 0 / 100 % (Light / Medium / Dark / No): each component c − c/4, c − c/2, black, whole; the SHR picture only, as the Apple's modes take POM2's CRT scanlines, which would otherwise stack on it | [C] names va 0x4129f8 (No, Light, Medium, Dark) index `au8VisibleScanLineShift` / `au64VisibleScanLineMask` (file 0x164a8 / 0x164b0, `Video_Report` va 0x4099a0), applied by `DrawVideo` as p − ((p >> s) & m) (va 0x40ac40-0x40ac58). [F] whether the card also gaps the Apple's modes (the subtraction recurs at eight sites) |
| Wide Borders | the border geometry above | [B] Brooks 2018 / [F] |

**MIXED band** under the card (`vidhd::mixedBandCrisp`): crisp in HDTV, HDTV
Black & White and IIGS; in NTSC/PAL it follows the user's MIXED text choice like
an Apple's own ([B] manual p. 4 "composite video monitor", [B] Brooks "models
NTSC color fringe artifacts", [B] IIgs HW Ref p. 82). Except under a text tint: a
fringed band has no exact white for `tintText` to remap, so a tinted band is
crisp in every mode. [F] all of it, settled by photographs of a card's MIXED
screen per Video Mode. The composite paths check for tint in the painted frame's
MIXED scanlines. The AppleWin pipeline also checks the frame's colours before
softening full-screen text in TV mode.

**Ctrl-6** (setting `vidhd_ctrl6_panel`, off by default). On the card the firmware
draws its panel when the guest READS Ctrl-6 at `$C000`, pausing the 6502 ("BASIC
receives the Control-6 in addition to VidHD", manual p. 3). POM2 opens its panel
when the host types Ctrl-6, without pausing and whatever the guest reads: an
opt-in, because the window is not the card's picture and the key still reaches
the guest.

## Snapshot and session

`"VDHD"` v3 (14 bytes): magic, version, `$C022` `$C029` `$C034` `$C035`, `$C021`
`$C02B` `$C068` `$C06E`, the panel's phosphor (`$FF` none). v1 and v2 load (the
rest at power-on); a v2 session record is accepted as canonical in its own form
(`SessionCards.cpp`). A v3 blob with a pause mask lacking bit 0, or a phosphor
other than 16/17, is refused whole. The blob is also the replay witness. AppleWin
also saves its ][+ memory mode, which POM2 has no use for. Record:
[session-format.md](../session-format.md).

## Not modelled

[Backlog](../backlog/display.md) DISPLAY-016..018: the card's text firmware
(PR#slot, ESC 4/8/1/2/3) and its extended text modes 80×45, 120×67, 240×135; the
card's own font per language (`$C02B`) and 50 Hz bit; `$C068`'s page and
write-enable bits; the per-Video-Mode artifact rules; SHR raster effects (an SCB
or palette change mid-frame shows next frame); the ][ / ][+ card with its own
main/aux copies; the card's memory copy under a pause. A mono monitor setting
does not tint the SHR picture.

**Questions for a card owner** (each settles an [F] above): photographs of the
HDMI picture of a //e with a VidHD (firmware 1.15) after `POKE 49186,214` and
`POKE 49204,6`, in TEXT and in MIXED over HGR, in each Video Mode; a `$C022` store
at a fixed line (a mid-frame split); `$81` stored to `$C029`; Light and Dark
scan-lines on an SHR picture; both Wide Borders settings in TEXT and in SHR;
Ctrl-Reset after setting colours; `PEEK` of `$Cn05`.

## Tests and cost

- `vidhd_card`: detection bytes, every register off real bus writes, reset,
  power-off, the pause and the held picture, NEWVIDEO bit 5 and the Monochrome /
  HDTV B&W / IIGS rules through `Apple2Display`, three `$C022` / `$C034` bands,
  border geometry, the firmware's tables, 320 / 320 + fill / 640 pixels and the
  640 quarters, scan-line gaps, the RamWorks bank, the publish through
  `Apple2Display`, the panel's colours, snapshot v1/v2/v3.
- `vidhd_preferences`: the panel's rules. `session_cards`: v3 record, a v2 record
  still loads. Catalog sweeps: `card_snapshot_contract`, `session_catalog`,
  `slot_configuration_coordinator`.
- Bench identity of the `$C02x` / `$C06x` slow path (2026-12-05):
  `tools/check_bench_identity.sh`, the four workloads of `tests/bench_golden.txt`
  identical (cycles and RAM hash); RAM and framebuffer hashes identical before
  and after the card's hooks on `--frames 30000` (][+ banner, //e). Wall time,
  Apple M1, interleaved, best of three on a loaded host: ][+ 6.86 s before,
  5.65 s after; //e 8.49 s before, 8.68 s after: noise, not a cost.

## VidHDCard: evidence for the text and border colours
Source: src/VidHDCard.h (SCREENCOLOR $C022, BORDERCOLOR $C034, colourTable, textColoursAt, borderColourAt)

SCREENCOLOR's high nibble is the text, its low nibble the background;
BORDERCOLOR's low nibble the border. Firmware addresses are virtual ("va") in
the card's firmware 1.15 (see DEV.md § VidHD (`VidHDCard`) for the sources).

That a //e's text takes the colours:

- [B] Manual 1.2 p. 6 "Display Registers" and p. 4 "Screen Colors": "The color
  selection also works on the Apple II and Apple IIe, even though those Apple
  II models don't normally allow color options for text modes." Manual 1.1
  (2019, firmware 1.15) lists the same registers.
- [B] J. Brooks, comp.sys.apple2, "VidHD - Saving Parameters?", 2019-10-17: on
  a IIe, "write a little startup program ... which pokes the desired settings
  into $C0xx for text color, border, language font, etc."
- [C] a2stuff/prodos-drivers `textcolors` README @ f7405756: software that
  relies on it.
- [D] AppleWin VidHD.cpp:29-31 @ d3c98bae: "Not supported yet: ... IIgs SCREEN
  & BORDER COLOR"; izapple2 cardVidHD.go:44-49 @ 9d8aafa5 does not implement
  them either. A gap in their models, not a counter-reading.

The shades (`colourTable`):

- [C] `ColorIndex_ColorTable_GS` in firmware 1.15 (va 0x4264f8, read via
  [sp+0x80]), 18 ARGB1555 words: the sixteen IIgs colours, then Green P31 and
  Amber P3, the Control Panel's two phosphor choices.
  `ColorIndex_ColorTable_GS_GRAY` is the same in grey, for HDTV Black & White.
- [C] The Control Panel writes Text / Background / Border into the same
  register image a guest's $C022 / $C034 write lands in (`Video_Report`, va
  0x409844, 0x409b18, 0x409a50), the border as (reg & $F0) | index.
- [C] A guest's $C022 (case va 0x412230): text = GS[D >> 4], background =
  GS[D & 15]; the grey table in HDTV Black & White (va 0x412634). $C034 (case
  va 0x4120d4): border = GS[D & 15].
- [F] The 5-to-8-bit expansion of each component (bit replication) is POM2's:
  the firmware hands an ARGB1555 framebuffer to the Allwinner H5's display
  engine (DE2.0) and never widens it itself (e.g. va 0x40c850). The engine may
  shift instead (at most 7 levels darker). Settled by: the DE2.0 spec's
  UI-channel input-format section.
- Apple TN IIgs #63's master colours are [B] for the IIgs only: not the card's.

Along the beam:

- [C]+[B] $C022 and $C034 are followed one value per scan line (the value in
  force when the beam reaches the line's first visible byte): the card draws
  "one 'beam position' ... every 980ns bus cycle" ([B] Brooks 2018), and the
  KansasFest 2022 slides call one colour the limit "without scanline
  tricks". [F] Inside a line the card may change colour at the byte; POM2 does
  not.
- [F] The MIXED band is tinted like full-screen text: the manual says only
  "text graphics modes"; assumed from the IIgs the card copies ([D] MAME
  apple2video.cpp:788-793, :1208-1210 @ mame0289).
