# Videx Videoterm (`VidexVideotermCard`) and the Card Monitor

Answers: how the Videoterm's bus, CRTC, picture, soft video switch and ROMs are modelled, and how a card's own picture reaches the screen.

Files: `src/VidexVideotermCard.h/.cpp` (the `SlotPeripheral` and its painter), `src/Hd6845Crtc.h/.cpp` (the HD6845S register file only), `src/CardVideoSource.h` (the seam the display calls), `src/Apple2Display.h` (`renderCardPicture`, `CardMonitor`)

Catalog key `videoterm`. A port of MAME `a2bus_videx80_device`
(`src/devices/bus/a2bus/a2videoterm.cpp`) plus the one thing MAME does not model: which
picture the monitor shows. The //e-era UltraTerm is its own card:
docs/dev/card-ultraterm.md § Videx UltraTerm. The motherboard LOWER CASE CHIP is another product:
[display-char-roms](display-char-roms.md).

## Constraints

- The v2.4 firmware hard-codes `$C0B0/$C0B1`, so the card only works in **slot 3**; the Slot
  Config row says so in red anywhere else (the card itself decodes in any slot).
- A foreign card in slot 3, this one included, blocks the Chat Mauve Eve's `$C0B0-$C0BF`
  window (`Memory::chatMauveBlockedBySlot3`).
- The picker offers it only on a ][ / ][+ (on an `iieMode` profile 80 columns are built in)
  and only with a firmware + the normal character set present.

## Bus map

a2videoterm.cpp:379-471 @ dc524e15.

| Address | Behaviour |
|---|---|
| `$C0nX`, any access, R or W | selects the VRAM quarter `((low4 >> 2) & 3) × 512` |
| even `$C0nX` | W = 6845 address latch (a read is *not* a status read on this card) |
| odd `$C0nX` | R/W = the 6845 register |
| `$CnXX` | firmware[`$300` + low byte], writes ignored |
| `$C800-$CBFF` | firmware[0..`$3FF`] |
| `$CC00-$CDFF` | the 512-byte VRAM window |
| `$CE00-$CFFF` | open bus; any access releases the window |

`takesC800()` is true (:122 @ dc524e15). `onReset` resets the 6845 only; the bank goes to 0
at a power cycle ([F]).

[B] From the card's own schematic, V8010 (Videx, 10 Aug 1980, page image), not from MAME:

- RS = A0 (MAME decodes offsets 0 and 1).
- The page latches take reads and writes and no RESET (MAME's `device_reset` puts them on
  bank 0).
- A 74LS139 over A9-A10 clears the `$C800` latch.
- In an even slot `$CnXX` shows firmware[`$200` + low byte] (`slotRomPage`), so v2.4 has no ID
  bytes there.
- A latch of A1 on each `$C0nX` access gives 8-dot cells instead of 9 (`eightDots_`, [B] also
  the manual p. 5-9): a 640-dot picture, 9/8 the frame rate, back to 9 at the next access with
  A1 clear, which v2.4 always makes.

Pinned `videx_videoterm_bus`, `videx_videoterm_render`, `c800_release`.

## CRTC (`Hd6845Crtc`)

MAME `mc6845.cpp` @ dc524e15: masks `register_w` 218-280, readable R12-R17 `register_r`
195-215, `device_reset` 1082-1108, HD `check_cursor_visible` 568-591, blink
`update_cursor_state` 815-843. The no-wrap compare of `check_cursor_visible` is NOT followed:
POM2 compares the 14-bit refresh address modulo $4000 ([B] HLN062 block diagram).

**No raster timer.** The frame is painted whole, and the blink phase is a pure function of the
CRTC frame index derived from `emuCycles` (`crtcFrameAt`: `emuCycles × fieldHz / cpuHz`), so a
paused machine's cursor freezes and a rewind restores the phase of its moment.
`Hd6845Crtc::fieldRateHz`: with R8 = 0, 17.43 MHz / 9 / ((R0+1)·((R4+1)·(R9+1)+R5)), 60.07 Hz
with the 60 Hz table.

**Three behaviours follow the Hitachi documents, not MAME:**

- [B] U70 data book (1985) p. 451 and p. 463: a RES leaves R0-R17 unchanged, so the cursor
  address R14/R15 survives a reset. `reset()` clears only the address register, which is not in
  R0-R17 (that part is [F]).
- [B] pp. 456-457: in interlace sync & video each field shows only the even or only the odd
  rasters, so the blink counts **fields**, not frames (`fieldRateHz()`, both Videx cards clock
  from it).
- [B] p. 454 Table 7 with HLN014 Tables 6-1/6-3: the "16 or 32 field period" is light **plus**
  dark, so the blink bit is 3 or 4 of the field counter, not 4 or 5. [A] Films of real BBC
  Micros show 32 fields for light plus dark, in both interlace modes (chip maker not shown;
  sources at `Hd6845Crtc::cursorBlinkOn`). The 16-field setting is not measured; phase unknown.

**Upstream MAME since `mame0287`**, state of 2026-11-01
([parite-mc6845](../archive/parite-mc6845-2026-11-01.md), 12 citations, no pin):

| Upstream commit | Date | What | Here |
|---|---|---|---|
| `200b348f59` (= `mame0287`) | 2025-08-22 | Stops resetting the line counter on a parameter change | Not applicable: no raster timer |
| `63f4974686` … `11aba59d10` | 2026-07 → 09 | Reorganisation, `started()`, attotime, `map()` (`mame0289` is inside it: lines moved) | Not applicable (no effect on the model) |
| `0b45ad90c8` | 2026-10-12 | Interlaced half-frames for the `mos8563` (opt-in) | Done for the HD6845S: `fieldRateHz()` |
| `f284e97683` | 2026-10-29 | R1/R6 = 0: black screen, sync kept | Same result: `paintPicture` paints black when `cols <= 0 \|\| rows <= 0`. [A] by report, a real HD6845 shows nothing at R1 = 0 but one scanline at R6 = 0 (T. Seddon, 6845-tests @ cb62b14d82, photo); that line is not modelled |

## Picture (`paintPicture`)

A port of `crtc_update_row` :473-500 @ dc524e15, walked the way `draw_scanline` walks a frame
(mc6845.cpp:846-883 @ dc524e15).

- 720 × 216, MAME's visible area (`set_raw(..., 720, ..., 216)` :200 @ dc524e15); 640 × 216
  with 8-dot cells.
- Character (row, col) = VRAM[(R12:R13 + row·R1 + col) & `$7FF`]. 16 bytes per glyph; the byte
  index is the raster (R9 = 8 → 9 rasters).
- 9 dots per cell = bits 7..0 then bit 0 **again** ([B] schematic V8010: the 74166's serial
  input is its own D0; manual p. 6-2 agrees). The UltraTerm's blank ninth dot is that card's
  rule.
- VRAM bit 7 selects the alternate set; the cursor inverts its whole cell on rasters R10..R11.
  Outside R1 × R6 rows the picture is black.

**Character sets.** `normal.bin` is required. The alternate set is `4.ic4.bin` (MAME's default,
inverse video) when present, else `~normal`: exactly `4.ic4.bin` on every raster the card
displays (0-8), checked byte for byte against the MAME set. The nine other MAME sets (APL,
Epson, French, German, Katakana, …) are not in the catalogue; Slot Config takes a raw 2 KB file
for either socket.

## The soft video switch

MAME gives the card its own screen. On a real machine the card's output went to the monitor
while the Apple was in TEXT with **AN0** set. POM2: `VidexVideotermCard::ownsScreen` =
TEXT && AN0. Evidence:

- The firmware's init ends `STA $C059` (vterm24.dis `LC82A`), its re-entry does it again
  (`LCA89`), the return-to-40 escape does `STA $C058` (`LC987`), and the ][+ RESET handler reads
  `$C058` (Autostart `$FA6F`), so Ctrl-Reset hands the monitor back.
- izapple2 implements the same rule (`cardVidexVideotern.go:131-139` @ 9d8aafa5).
- [B] Videoterm manual § 6 p. 6-6, "Soft Video Switch Theory of Operation": 80 columns when the
  colour killer is on (TEXT) and AN0 is on. **The same page says "$C058" turns AN0 on and
  "$C059" off: a typo**, against Apple's map, its own paragraph (Autostart turns AN0 off), its
  installation step and the firmware listed in the same manual (`STA $C059` at SETEXIT
  `$C82A`). Do not swap them.

AN0 lives in `Memory::DisplayState`: written under `stateMutex` like the other fields, cleared by
`resetSoftSwitches`, carried in the snapshot trailer (the loader patches the published
frame-start copies too). So the display reads it from the PUBLISHED per-frame snapshot, it folds
into `applyIdleSwitchOverride`, and it is in the static-text skip key, which compares the struct
wholesale.

## The display seam (`CardVideoSource`)

- `Apple2Display::setCardVideoSource(CardVideoSource*)`: non-owning, set by
  `MainWindow_SlotConfig.cpp`'s dispatch, cleared by the slot-rebuild pre-clear hook in
  `MainWindow.cpp` next to `setChatMauveCard(nullptr)`.
- In `render()`, once the published state is known, `renderCardPicture` paints the card into
  `frameCard_` and publishes it (`useCardPicture_`; `width()/height()` return the card's size).
- Such a frame produces **no composite signal** (`signalProduced()` false), so every pipeline (OE
  GPU, OE CPU, AppleWin) presents the framebuffer. The lit colour is `textLitColor(hiResMode)`,
  so the mono monitors tint the 80 columns like the Apple's 40.
- A card frame publishes **no static-text key**, so the next Apple frame always repaints.
  `setUseFrame80()` and `scheduleCpuDemodInto80()`, the doors every Apple frame goes through,
  clear `useCardPicture_`.
- The picture keeps the 4:3 on-screen box (the layout uses `Apple2Display::kWidth/kHeight`); the
  texture is reallocated on the size change (`MainWindow_Screen.cpp`).
- **Why an interface, not a sibling `Apple2Display_Videx.cpp`:** `Apple2Display.cpp` is linked by
  ~50 hand-listed test and tool targets, and a direct call into the card would add the card and
  its CRTC to every one of those link lines. The painter and the switch rule live in the card;
  the publish step is inline in `Apple2Display.h` because the `.cpp` is close to its
  `tools/file_size_budget.txt` ceiling.

## Card Monitor

What reaches the screen when a card has its own picture is `Apple2Display::CardMonitor`:

| Value | Meaning |
|---|---|
| `Auto` | the card's rule: for the Videoterm TEXT + AN0, from Videx's SVS-000 schematic |
| `Apple`, `Card` | a manual switch, or a monitor cabled to one source (Merlin's `VID 0` leaves AN0 up, and on the real machine the stale 80 columns stay) |

- `Card` shows the card's picture only while it has one (`CardVideoSource::hasOwnPictureNow`): a
  VidHD with Super Hi-Res off (NEWVIDEO bit 7 clear) shows the Apple's modes as the card draws
  them, and the panel says so instead of painting aux RAM as SHR (pinned `vidhd_card`).
- The Card Monitor panel sets it (`card_monitor_switch`) and shows the card's picture in its own
  window: Apple video + the panel is two monitors. After sbabcoc's ReplicApple2Plus.
- **It is a tab beside the Apple II Screen.** Every dock preset puts `###cardMonitor` in the
  screen's node, and on first appearance in an existing layout it joins that node
  (`SetNextWindowDockID`, FirstUseEver). Plugging a card that has a picture opens it; the Apple II
  Screen stays the selected tab, at startup and after such a plug (`focusScreenFrames_`), and has
  no close button. Any rearrangement is ImGui's, saved in `imgui.ini`. (The screen's ImGui CRC32C
  TabId is `0x552F64CB`.)

## ROMs

None tracked. RomFetch pulls all four (POM2's archive.org `pom2_firm.zip` first, else RetroBIOS
`bios/Arcade/MAME/a2vidtrm.zip`), CRC + SHA-256 gated.

| `roms/` file | MAME member | CRC32 | Role |
|---|---|---|---|
| `videx_videoterm_v24_60hz.bin` | `6.ic6.bin` (2 KB, upper KB `$FF`) | 5776fa24 | firmware, BIOS 0: preferred |
| `videx_videoterm_v24_50hz.bin` | `videx videoterm rom 2.4.bin` (1 KB) | bbe3bb28 | firmware, BIOS 1: fallback |
| `videx_videoterm_char_normal.bin` | `videx videoterm character rom normal.bin` | 87f89f08 | normal set: required |
| `videx_videoterm_char_inverse.bin` | `4.ic4.bin` | 8a497a48 | alternate set: optional |

The two firmwares differ in four bytes, all in the 6845 init table at offset `$A1` (R0
`$7B`/`$7A`, R4 `$1B`/`$22`, R5 `$08`/`$00`, R7 `$19`/`$1D`): the 50 Hz one only changes the
blink rate here.

SETUP's "already initialised" marker (`$077B AND $F8 = $30` skips the 6845): POM2's power-on
`$FF` never trips it; planted, the real firmware skips. Pinned both ways in
`videx_videoterm_boot`.

## Snapshot

`"VDXT"` v1, or v2 while the cells are 8 dots wide: magic, version, bank quarter, R0-R17, address
latch, 2 KB VRAM. Refused whole when foreign, short, of another version, or carrying a bit a
register's mask forbids.

## Not modelled

The 6845's light pen and status register (interlace sync & video IS modelled: R9 + 2 rasters per
row); a raster-accurate CRTC (a mid-frame R12/R13 write shows next frame); the blanking during a
`$CC00-$CDFF` access (header); the optional soft-switch hardware beyond the TEXT + AN0 rule; the
other character sets.

## Tests

`videx_videoterm_bus`, `videx_videoterm_render`, `videx_videoterm_snapshot` (synthetic ROM +
font); `videx_videoterm_boot` (ROM-gated, SKIP 77: `PR#3` on the real ][+ ROM → 6845 at
80 × 24 × 9, AN0 set, `]` and `PRINT 6*7` → `42` in the card's VRAM, 720 × 216 published;
Ctrl-Reset → AN0 clear, 40 columns); the catalog sweeps `card_snapshot_contract` and
`slot_configuration_coordinator`.
