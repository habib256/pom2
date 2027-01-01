# Character generators, the Videx LOWER CASE CHIP, national keys

Answers: which glyph set a machine shows, how a character ROM dump is normalised, and which keys a national set brings.

Files: `src/CharRomCatalog.h/.cpp`, `src/CharRomDump.h/.cpp`, `src/Memory.h` (`loadCharRom`), `src/Apple2Display.cpp` (`lookupCsbitsGlyph`), `src/keyboard/NationalKeys.h`

Not to be confused with the Videx **Videoterm**, the 80-column card with its own
character generators: [card-videx-videoterm](card-videx-videoterm.md).

## Which set a machine starts with

- `loadProfileCharRom` (`CharRomCatalog`) walks the profile's probe order and
  passes over a file of a wrong size. Each locale is selectable from the catalog.
- A 1983 //e with neither of its dumps has its set rebuilt from the Enhanced
  //e's: 342-0133-A and 342-0265-A differ in the 32 glyphs `$40-$5F` only, which
  are `$00-$1F` again before MouseText (byte for byte, `char_rom_catalog`). That is
  the browser's case: its bundle has the 1985 set alone.
- With no usable file `Memory::clearCharRom` leaves the built-in font, never the
  glyphs of the machine before. ROM Status names the stand-in.

## Normalising a dump

`Memory::loadCharRom` opens, sizes and, for an 8 KB part, picks the bank;
`pom2::normaliseCharRom` (`CharRomDump`) decides the rest. Two properties are NOT
knowable from a dump's size:

**The inverse/flash range.** In the 4 KB //e dumps and AppleWin's
`Apple2_Video.rom`, bit 7 of each byte marks the range that renders inverse. The
catalogued 2 KB Videx LOWER CASE CHIP dump (fetched, not tracked) carries the marker too:
all 512 bytes of glyphs `$40-$7F` have bit 7 set. `normaliseCharRom` scans the
first 1024 bytes and selects the marked rule; only an unmarked 2 KB dump uses the
offset fallback (first 512 bytes). **Trap:** getting this backwards inverts the
entire normal range, and because the glyph SHAPES are unaffected it is invisible
in a screenshot of ordinary text.

**Whether there is lowercase.** "2 KB" does not mean "no lowercase": that holds
for the stock II/II+ generator and is wrong for the **Videx LOWER CASE CHIP**
(1980), a 2 KB drop-in for the motherboard generator that exists for those
glyphs. The test comes from the Videx manual's description of the stock part:
*"Characters 80 — BF are identical to characters C0 — FF"*. A generator that adds
lowercase breaks that equality, so `loadCharRom` compares the two 512-byte blocks
and publishes `Memory::charRomHasLowercase()`.

The display folds nothing (`Apple2Display::lookupCsbitsGlyph`): it draws whatever
the dump holds at the code, which on a stock 2513 is the punctuation real hardware
shows. Only the tests and the Paint host's machine font (`Pom2HgrPaintHost.cpp`)
read `charRomHasLowercase()`.

Pinned by `videx_lowercase_char_rom`: both dumps, the equality, the bit order and
the ranges. Catalog key `videx_lc`, file `roms/Videx Lower Case Chip ROM.bin`; a
II/II+ part, since a //e already has lowercase.

## Dual-bank set on AN2 (French Touch)

The Unenhanced //e the French Touch corpus targets has no MouseText, so demos
that draw block art bring their own generator. "Block ASCII Anthology" ships
`eprom2164.bin` (8 KB) with TWO fonts, a normal-text intro and block glyphs, and
the char ROM's A12 wired to **annunciator 2**: `$C05C` (AN2 off) / `$C05D` (AN2 on)
flips the whole font (apple2history.org ch. 12, grade E; the ][ j-plus katakana
toggle is the canonical case).

- `Memory::loadCharRom` with the sentinel `bank = -1` keeps both 4 KB sets, each
  normalised. `charRomActiveData()` / `charRomActiveSize()` return the live set
  from the AN2 state; the text renderer and the frame-cache key follow it, so an
  AN2 flip re-renders.
- Catalog entry `//e — French Touch (Block ASCII custom)`, key `iie_ft_block`,
  `roms/apple2e_char_ft_blockascii.rom`.
- **A localized //e does not work this way.** Its national set is selected by a
  manual switch line, ALTCHR: [B] Apple schematic 050-0054-A, A2E EURO, 1982, page
  image, sheets 2-3 (from the "LANGUAGE SWITCH" connector to the keyboard ROM's
  A10 and the video ROM's A12, while AN2 goes only to the game socket); Sather,
  *Understanding the Apple IIe* pp. 7-14 and 8-19 (page images), says the same;
  [D] MAME `apple2e.cpp` @ 048fffe1, `kbd_lang_select`.
- A plain 4 KB ROM leaves AN2 a no-op, as on a US //e whose X2 / X3 pads are as
  delivered: [B] Sather, *Understanding the Apple IIe* Fig. 7.4 p. 7-11 and
  p. 8-11, page images: X3 on Rev B puts AN2 on ENVID', which blanks the stock ROM
  and picks the second keyboard set; X2 on Rev A, the keyboard ROM's A10.
- The 342-0274-A FR/US entries stay single-bank (`bank` 0/1).

Pinned by `char_rom_catalog`.

## The dumps behind the catalog

| Set | Key / file | Facts |
|---|---|---|
| Enhanced German, 342-0275-A | | built from the unenhanced German set and the US set's MouseText (`addMouseText`); the pair has the CRC32 MAME lists, `dac59882` |
| US Enhanced, MouseText IIgs | `iie_us_mt_iigs`, `roms/apple2e_char_us_mt_iigs.rom` (`//e/c — US Enhanced (MouseText IIgs)`) | 342-0265-A with MouseText `$46/$47` replaced: the two-glyph "running man" becomes the later MouseText's Return symbol and title-bar stripes, the glyphs of the IIgs character ROM (which stores that block bit-inverted at `$200`) |
| ReActive | `iie_reactive`, `roms/apple2e_char_reactive.rom` (`//e/c — ReActive (custom)`) | ReActiveMicro's ReActiveText: the same `$46/$47`, 21 redrawn characters (`@ B D G J K V ! " ' * , 0 5 9 ; ? q r w`, dotted zero), and **`$7F` DEL drawn as an Apple logo** instead of the checkerboard: a program that shades with DEL shows apples |
| Enhanced French, MAME `apple2eefr` `342-0274-a.e9` | `roms/342-0274-a.e9` | CRC32 `8f342081`, MouseText in both banks |
| Unenhanced French, MAME `apple2efr` `341-0163-a.e9` | FR bank `roms/apple2e_char_fr.rom`, US bank `apple2e_char_us_unenh.rom` | CRC32 `1824d614`, `BAD_DUMP` because rebuilt from the enhanced one; the same 8 KB with uppercase in `$40-$5F`. ReActiveMicro labels this unenhanced dump "342-0274-A": POM2 already has all its glyphs |

Neither edited US set touches the upper 2 KB, which on a //e are the lo-res dot
patterns, not glyphs. `char_rom_catalog` pins both edits glyph by glyph, and
the CRC32 of the built German set.

## National keys (`keyboard/NationalKeys.h`)

The same switch turns the keyboard ROM, so a French, Canadian, German or British
set also names the keyboard: the host's `é`, `ß` or `£` types the code Apple's
tables give it (`é` = `$7B` = `{`; [B], page images named in the file). Any host
layout works: the character counts, AltGr's included. With an American set, or on
a ][ / ][+, nothing changes.

- *No dead keys.* `^` and `¨` are plain keys there, and no set has `ê`: the host's
  `ê` types `^e`, the two strokes that made it.
- *Ctrl and the Apple keys* on `é § è ç à ù`, `ä ö ü ß` and the Canadian `à ù é`
  give the tables' codes (Ctrl+`à` = `$00`). Not in a browser, which names no key.
- *Paste* (clipboard and text file) keeps those characters; others lose their
  accent. `--paste` and the AI server type the bare letter.
- *Caps Lock* follows the host: on the French machine it shifts every key ([B]
  *Apple IIc Technical Reference*, 2nd ed., p. 483), so `é` gives `2` there; the
  `É` some hosts send is in no French set and types nothing.
- The on-screen keyboard keeps its American legend and codes.

Pinned by `char_rom_catalog` and `key_chord_policy`.
