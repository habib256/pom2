# Le Chat Mauve and the other RGB cards (`LeChatMauveCard`)

Answers: what each RGB card variant decodes, which switches it has, and how the card, `Memory` and the display share the work.

Files: `src/LeChatMauveCard.h/.cpp`, `src/Apple2Display_ChatMauve.cpp`, `src/Apple2Display_Internal.h`, `src/LeChatMauve_ImGui.h/.cpp`, `src/Memory.h` (`setAuxShadow`)

The research (manuals, the Video-7 patent, the Eve's PLA dump, fenarinarsa's
measurements, Purplesoft's own code) is [chatmauve_plan](../chatmauve_plan.md),
"plan" below. This page is the model as built.

## Variants

One card, setting `chatmauve_variant`:

| Value | Card | Notes |
|---|---|---|
| `feline` | Le Chat Mauve Féline | default |
| `iic` | Adaptateur IIc | forced on every //c-class profile, whatever the setting |
| `eve` | Eve | plugs into slot 3 and the aux slot at once |
| `video7` | Video-7 | DIP-switch text colour: `chatmauve_video7_text`; inverse characters kept black and white |
| `rvb` | RVB Graph (II / II+) | slot 7 only |

**UI.** The model is chosen in **Slot Configuration**, a "model" combo under any
slot row set to Le Chat Mauve, staged and applied like the slot itself. On a
//c-class profile the row says the model is fixed by the DB-15 connector (enforced
at plug time). The Chat Mauve panel shows a live variant combo, the latch, what
the card decodes, and on the Eve the eight switches (a click is a `STA $C0Bx`) with
CPREG and whether the aux shadow is armed.

## Division of labour

The card owns the *state*: the patent's 2-bit mode latch, the Eve's eight
switches and CPREG. It answers three questions: `dhgrMode()` (what DHGR means
after the variant's fallbacks and the Eve's table IX-1), `hgrMode(an3On)`,
`textMode(eightyCol, an3On)`. `Apple2Display` routes on the answers
(`renderInternalBandImpl`) and owns the pixel rules; the painters are in
`Apple2Display_ChatMauve.cpp`, the shared page/band helpers in
`Apple2Display_Internal.h`. `renderStateKey()` folds everything that changes
pixels without a video event into the text-frame skip key, the Video-7's
DIP-switch text colour included (`le_chat_mauve_smoke` § 15).

On `$C0F0-$C0FF` and `$C700-$C7FF` the card drives nothing: reads return the
floating bus, not `$FF` (`le_chat_mauve_smoke`).

## The mode latch

- AN3 clocks 80COL. AppleWin clocks /80COL, so the enum numbering is the
  **bit-inverse** of AppleWin's for the same `STA $C05E/$C05F` sequence.
- `clockFifo` stamps the latch ring with `Memory::videoAccessCycle()`, the data
  cycle the video events carry, not the instruction start, so a frame whose first
  event is the `$C05F` edge itself is clocked once (case 5 of
  `chatmauve_latch_split`, which drives the stores through a real `M6502`).
- **Beam-raced:** every clock appends a timestamped (cycle, fifo before/after)
  edge to a small ring; `forEachBeamSegment` replays the latch alongside
  `DisplayState`, so a mid-frame `$C05E/$C05F` paints each band with the latch of
  its own moment (`renderDhgr` reads it through `bandLatch_` / `dhgrModeFor`).
- **Trap:** every latch move that is NOT a bus clock (the panel's force-mode and
  re-arm, a model change: `setLatch`) must leave an edge in the ring too. A
  beam-raced frame seeds its replay from `latchBefore()`, not `currentMode()`;
  without the edge a forced mode shows only on event-free frames (case 6).
- **Power-on is per variant**: Video-7 560 mono, the others COL140. The patent and
  the Video-7's manual (§ 7.6.1) power up in 560 mono.
- **Ctrl-Reset leaves the latch alone**: a real //c adapter keeps it across a
  reboot. The ROM's reset `$C05F` clocks it once with 80COL off, whatever AN3 was:
  RESET' leaves AN3 low ([B] Sather, *Understanding the Apple IIe* p. 7-3 note 1,
  Table 7.1 p. 7-5, page images; plan § 3.1). [D] AppleWin `RGB_ResetState` differs:
  it re-arms COL140 at both.

## Féline and //c adapter

As AppleWin `RGBMonitor.cpp`, itself validated by fenarinarsa on a real //c
adapter; pinned dot for dot by `chatmauve_dot_rules` against ports of
`UpdateHiResRGBCell` and `UpdateDHiResCellRGB`.

- *HGR*: 140 cells of 2 dots aligned to the line, 3-dot window; `010` / `101` →
  the cell's colour (bank = bit 7 of the dot's OWN byte), anything else → its own
  bit. No half-dot shift, no fringing. The latch does not touch single HGR (AppleWin never
  consults it there). AN3 off
  → **mono** (`POKE -16290,0`).
- *DHGR mixed*: per-BYTE 560/140 mux over a free-running 4-dot cell latch. A colour
  cell that runs into a BW byte is **cut**; a BW byte that runs into a colour byte
  has its **last dot repeated** to the next cell boundary. The cell's colour is the
  raw stream's nibble on the grid wherever its bits come from (not MAME's
  byte-level rule, which paints a partial cell from the mixed nibble).
- `invertBit7` flips the per-byte selector here and nowhere else. Setting
  `chatmauve_invert_bit7`, CLI `--rgb-card-invert-bit7`: [D] AppleWin's Dragon Wars
  convenience; on a real //c adapter Dragon Wars shows B&W.
- 160 chunky → COL140 (no such mode on the Chat Mauve boards).

## Video-7

Keeps the four patent modes. 560 and 140 are MAME `dhgr_update` rgbmode 0 and 3;
the mixed mode is the measured rule above; the 160 mode follows the patent:

- **160-wide mode.** Each video byte is two 4-bit codes over its own seven dots,
  across the whole 560. [B] US 4,631,692, "THE 160x192 VIDEO MODE": the latch
  "holds it for seven 14 MHz pixels", the transfer "must occur twice during the
  seven 14 MHz pixel duration ... Since 80 such periods exist in a horizontal line
  ... a total of 160 different four bit codes". Not [D] MAME @ e1479b7a (three
  dots a code, 480 wide between black margins; its own comment: the aspect ratio
  "won't be perfect").
  - [A] The low nibble first: an owner's report, D. C. Johnson, *Apple Assembly
    Line* 1986-08 (the patent: "the reverse order may also be selected").
  - [F] The 4 + 3 split of the seven dots. [D] AppleWin `UpdateDHiRes160Cell` @
    7fd7fd7c makes the same two choices, its cells two dots further right.
  - `video7_parity_smoke` pins the geometry, one case by hand.
- **F/B text**: AN3 off, 80COL off, high nibble = foreground (MAME's `m_dhires`).
- **F/B HGR** when AN3 is off (MAME `hgr_update`'s
  `rgb_monitor && m_dhires && !m_80col`).
- **Plain HGR** (AN3 on) is MAME's rule: `renderHiResVideo7`, [D]
  `artifact_color_lut[1]` @ mame0289. A film of the card refutes the Féline's; the
  exact rule stays open (plan § 3.1.2).

## Eve

**Switches.** Eight, at the sixteen addresses `$C0B0-$C0BF` (slot 3's window).
`Memory` forwards the window through `SlotBus::broadcastVideoSwitch{,Write}` only
while slot 3 is empty or holds the Chat Mauve. [B] A write sets a switch and
latches the byte into **CPREG**; all off at power-on; Ctrl-Reset clears them
unless LOCKRES (manual pp. 117-119). POM2 also decodes reads [F].

**Modes**, from table IX-1 as **Purplesoft's `& GR 1..10` switch tables** select
them (`PURPLESOFT*` rev B, runtime `$E06F-$E0A0`):

| HR bits | AN3 on | AN3 off |
|---|---|---|
| 000 | HRAPPLEII | COL140 |
| 100 | SPEC1 | COL280A |
| 110 | SPEC2 | blank |
| 010 | | COL280B |
| 001 | DASH | black |
| 011 | HRBW | **BW560** |
| 101 | | black |
| 111 | | CP280 |

- AN3 off, HR 000: COL140 whatever the patent latch says while ENHRCPREG is on ([C]
  `& GR 6` leaves it at 00 and expects COL140). With ENHRCPREG off the latch rules
  ([A] second-hand: the AppleColor demo vs Purplesoft, plan § 6).
- Beyond HR 000 the HR switches alone select the DHGR mode. 001 and 101 are black:
  the PLA drives no colour [B].
- **110 and 111 have no 80COL requirement** ([B] table IX-1 Note 2 only; [C]
  Purplesoft leaves it at the `& TEXT` setting for mode 9): the Eve is the aux
  memory and has the attribute byte regardless. Only the 560-dot modes need
  80COL's doubled shift rate.
- 011 BW560: [B] the scan prints HR2+HR3, the same pair as HRBW; do not read it as "HR3 alone".
- CP280 = the fg/bg HGR painter with the Eve's nibble order. COL280A/B = the 560
  stream in **2-dot cells** (code = dot + 2·next), read off the bytes Purplesoft's
  `& PLOT` writes (plan § 6, closed).
- Single HGR: each switch changes the LCM rule by itself (`eveHgrRules`): HR1
  blackens the gap of `11011`, HR2 whitens the dot of `00100`, HR3 (DASH) blackens
  every one-dot gap; HR2+HR3 without HR1 is black and white. [B] The Eve's PLA,
  whose fuse map is the colour decoder (pin roles inferred, wiring partly traced on
  the board photos, plan § 3.5.1); `chatmauve_dot_rules` § 5 compares all eight
  values with its terms.

**Text.** TXT16 = colour text with **high nibble = background**, 80COL off, no AN3
condition. TXTGREEN = a white → green pass over the text rows (40 and 80 columns,
the mixed-mode band too). The green is palette code 12, the manual's "vert": the
card can only output one of its sixteen codes ([B] Eve manual § IV-6, "16 couleurs
différentes", and p. 121, the 4-bit TTL output; page images), and [B] the
green-text term of the PLA drives bits 2 and 3 of the colour number (pin roles
inferred, plan § 3.5.1). `le_chat_mauve_smoke` § 9.

**CPREG auto-write** is a `Memory` hook, not a video rule: `setAuxShadow`. While
TXT16 (text page) or ENHRCPREG (HGR page) is on and LOCKCPREG off, a CPU write that
lands in MAIN inside the page also deposits CPREG in AUX at the same address:
`PRINT` in colour, HPLOT in CP280, without the program touching aux.

- No cost on the hot path: arming clears `writable[]` over the page so `memWrite`'s
  own test sends the write to `memWriteSlow`, the write watchpoints' trick.
  `ramWritable()` reports the page writable; the two diversions are pinned to
  coexist (`le_chat_mauve_smoke` § 7).
- The card programs the hook from its switches (`setMemory` at plug time, disarmed
  on unplug).

## RVB Graph

[B] From its manual and its patent FR 2 509 560, the card's whole TTL schematic.
`renderHiResRvbGraph` paints it. Rules, grades and what stays [F]:
[plan § 3.6](../chatmauve_plan.md#36-the-rvb-graph-ii--ii). The four-strobe
description in a forum thread is about a different card.

| Register | Data | Meaning |
|---|---|---|
| `$C0F0 + S + U + K` (control) | `16·(15−CT)` | CT = inverted text colour; S = dotted lines / four-colour system; U = use the registers (else usual colours with white = CT); K = lock the registers and make RESET ignore the card |
| `$C70F/$C71F/$C72F/$C73F − Bn` (eight, colour) | `15−Cn` | Cn colours an isolated dot by position (column parity + bit 7), Bn a run by its leftmost dot |

- The 0 before a lit dot takes the LEFT neighbour's C colour, even after a run, in
  the bit-7 bank of its own byte; an S = 2 run keeps its first dot's bank.
- The colour registers answer all of `$C700-$C7FF` (A6/A7 not decoded) and a READ
  writes them too, as a read of `$C0Fx` latches the control register (no R/W gate).
  The floating bus still comes back on the read.
- `tintText` gives the text rows CT (shared with the Eve's TXTGREEN).

**Slot 7 only.** [B] Its manual, ch. I / V: SYNC (pin 19) and COLOR REF (pin 35)
reach slot 7 alone, and every program writes its registers there.
`LeChatMauveCard::variantFitsSlot` is the one rule:

- Slot Config's combo shows the RVB Graph **disabled with that reason** outside
  slot 7 (not hidden: the row says where the model goes); the panel greys it;
  `DevicePanelCoordinator` refuses, and does not save, a request that gets through.
- A saved `chatmauve` in another slot with `chatmauve_variant=rvb` is **plugged as
  the Féline** (`LeChatMauveCard::variantForSlot`), with a log line and a red note
  on the row. The setting is kept, so moving the card to slot 7 restores it.
- [F] The Féline is a choice: a real RVB Graph in slot 3 gets no sync and no colour
  reference, which is not modelled.

Pinned in `le_chat_mauve_smoke` and `frontend_device_panel_concurrency`.

## Colour text (`renderTextChatMauveFgBg`)

40 columns: the character code comes from main, and the aux byte at the same
address holds the cell's two lo-res colours. The Video-7 puts the foreground in the
high nibble, the Eve (TXT16) the background; `auxHiIsForeground` picks. 7-bit glyph
doubled to 14 dots. Port of MAME `text_update` (`:785-788 @ mame0289`) +
`render_line_color_array` (`:568-580 @ mame0289`) for the nibble math.

## Palettes

| Cards | Palette | Source |
|---|---|---|
| RVB Graph, Féline | `kChatMauveDacPalette` (`chatMauvePalette()` picks it for lo-res, DHGR and the text tint) | the resistor DAC: [B] FR 2 509 560 Fig. 5; for the Féline also [A] board photos |
| Eve, //c adapter, Video-7 | AppleWin's capture, which has a colour-matrix error of its own | plan § 3.7 |

- Each DAC level is 255 × the conductances on / all of the gun's: R 145 / 110,
  G 152 / 103, B 78 / 125 / 52. The figure's "620" is read 620, not 680: the same
  glyph is the middle digit of "820", and no 880 Ω part exists.
- Code 5 is the brighter grey ("gris 1"), code 10 the darker ("gris 2").
- Pictures converted or previewed for an RGB card take the Féline's colours.

Checked against primary documents on 2026-12-04 and found right: the hi-res colour
map and its bit-7 rule, the Eve PLA's hi-res terms, SPEC2, the 140-colour double
hi-res and the mixed mode's rule, the text colour registers, the Péritel levels (no
gamma added).

## Snapshot

Blob v5 = latch + Eve switch byte + CPREG + the RVB Graph's register file. A v4
blob's strobe byte is dropped and the registers restore to power-on; a v2 blob's
two toggles land on TXT16 / TXTGREEN (they were those switches under wrong labels).
The variant and `invertBit7` are user settings and stay out.

## Not settled [F], and what would settle it

| Unknown | Settled by |
|---|---|
| The Video-7's own colours (the patent leaves them to the monitor's maker) | a capture of an AppleColor 100 |
| The Video-7's exact hi-res rule (plan § 3.1.2) | a sharp photo of an AppleColor Monitor 100 with bytes 00-FF, alone and in pairs (plan § 6) |
| Lo-res and double lo-res on the //c adapter, which has no data bus and must decode the dot stream | a capture |
| Double lo-res on the Eve (reported unsupported, [E]) | an Eve owner's capture of a DGR screen (plan § 6) |
| The Eve revision A's colour order (manual p. 127; POM2 models rev B only, plan § 1) | nothing named |
| Which byte's bit 7 colours a hi-res cell that crosses a byte boundary on the Féline ([D] only; on the Eve the dot's own, from its PLA, pin roles inferred, plan § 3.5.1) | nothing named (plan § 3.2) |
| Whether HRBW keeps the half-dot shift of a bit-7 byte (plan § 3.5.1; POM2 draws none) | a continuity check on a board (plan § 6) |

**Not modelled** (plan P5-P6; P3 and P4 are done): the Eve's `$C0Bx` switches land
per frame (they push no video events); the //c adapter's inferred-80COL quirk (P5)
has no grounded mechanism on record.

## Tests

`le_chat_mauve_smoke`, `chatmauve_dot_rules`, `chatmauve_latch_split`,
`video7_parity_smoke`, the `cm/<variant>/…` block of `display_golden_hash`;
`chatmauve_feline_screens` pins Arlequin's seven screens and Extasie's mixed-DHGR
title page. `tests/purplesoft_eve_probe.cpp` boots the maker's demo disks
(Purplesoft, Extasie, Arlequin via `POM2_PROBE_DISK`) for the visual check
([test_corpus](../test_corpus.md) § 5).
