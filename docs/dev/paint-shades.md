# Paint editor: four-ink shades (Rows pattern)

The rule that generates the six shade levels of a Rows mix, and how far it was checked against Blazing Paddles.

Files: `src/hgrpaint/HgrPaintModel.*` (`hgrShadeDot`, `hgrShadeInk`), `src/hgrpaint/HgrPaintEditor_Pattern.cpp`

Blazing Paddles' "textured hues" use four inks at once: its mix of two colours (first on the even lines, second on the
odd ones) with a texture of its own on each line, e.g. green with white dots on the even lines, orange with black dots on
the odd ones. POM2's pen holds the two colours plus a **shade level** (`HgrMix::shade`, `PenMix::shade`, 1-6, light to
dark), offered on the Shades row while the pattern is **Rows**. HGR only: on the 16-colour pages a "line's own colour with
white dots" has no natural form, and the row keeps its two-ink shades.

## The rule

Notation: a colour pixel is the dot pair (2X, 2X+1); green/orange light the odd dot, violet/blue the even one. L = the
colour with white on every other colour pixel, D = with black on every other one, P = plain; h = (y >> 1) & 1. Everything
repeats every eight dots and four lines, **anchored to the screen**.

- **Two hues** (the four-ink case): even/odd lines are L/L, L/P, L/D, P/D, D/D, D/D for levels 1-6. Light lines keep the
  colour on the pixels of parity (y + a) & 1 at level 1 (a checkerboard of white pixels) and (h + a) & 1 at levels 2-3,
  a = 1 when the FIRST colour lights even dots; dark lines at levels 3-4 on parity h. Level 5: hues on the same dots,
  parity y & 1; on opposite dots a staircase (the kept dot moves one dot right a line). Level 6: same dots, parity h;
  opposite, parity 0 (vertical stripes). Each line keeps its own bit 7, so green/orange or violet/blue never clash. A
  colour WITH ITSELF has black odd lines at levels 3 and 6.
- **Black with a hue**: a ramp; both lines show only some of the hue's dots (the black line too): 3/4, 3/8, 1/2, 1/4,
  1/8, 1/16.
- **White with a hue**: the hue's line L (2), D (3, 6), plain (5), or white but one colour pixel in four (1, 4); the white
  line grey bars (two dots of four, phase by h and the hue's dots), white (1), or one pixel in four of the hue (4).
- **Black with white**: bars of two dots in four, phase 0 / the line number (a staircase) / 0 on white lines only / 1 /
  minus the line number / 1 on white lines only.
- **Black alone, white alone**: levels 1-3 are bars on every line, bars on even lines, two dots of eight on even lines
  (black), and their negatives in white (bars on odd lines, two dark dots of eight on every line, on even lines); levels
  4-6 are 1-3 one dot to the right.

## Evidence

[C] The program running in POM2, black-box (the copy described in
[patterns](paint-patterns.md#rows-greys-shades-row-recent)): for each of its 72 colour choices (8 primaries alone, 64
ordered MIX pairs) the six shades painted as filled boxes of 7 bytes x 27 interior lines, at an even and an odd first line
and both byte parities, and $2000-$3FFF dumped: 432 boxes, 81 648 bytes, kept outside the repo. Nothing disassembled, no
table or icon copied: the rule is stated in POM2's terms and `hgrShadeDot` GENERATES every line from its own colour.

Checked against the dumps (scratch comparison, `hgrMixStrip` per shade):

- **Every dot matches except 756 bytes**: the four "colour mixed with itself" choices at levels 3 and 6, where Blazing
  Paddles' MIX gives D odd lines but its single colour black ones. POM2 has one pen for both and takes the single-colour
  shades.
- Bit 7: lines of a hue always match. Lines of black or white take the hue partner's bit 7 (or keep the page's) where the
  program writes the tint picked (black1/black2, white1/white2), and a byte left black keeps the page's bit 7
  (16 200 + 5 198 bytes; 378 bytes over the choices made only of the first tints).

**Unverified**: the shades on real hardware (the dumps are POM2 running the program); only box interiors were sampled
(seven byte columns each, both byte parities, never the screen edges); the program's own brush and fill with shades were
not dumped.

## The pen

- "None" leaves the odd lines alone and gives the even ones the primary's own shade. **Shift** moves the texture one
  colour pixel (two dots). Swap exchanges the lines. Picking another pattern drops the shade.
- A shade is plotted dot for dot where it lands (`applyShadePlot`, mirrors included: no column snap). Fill writes it
  through `fillRegionMix`, the strip through `hgrMixStrip` (`hgrShadeInk`: the ink and a bit 7 per line).
- Settings: `hgr_paint_pattern_shade` (the HGR pen's, saved from a 16-colour page too). A Recent entry with a shade has an
  eighth field (`formatPenMixes`; seven are still read, and a list without shades is written with seven). Read back on a
  pattern other than Rows, the shade is dropped (`restoreSession`, as the swatch draws it).

## Tests

- `hgr_paint_fill_pattern` (`testFourInkShades`): 36 ordered pairs of the six colours x six levels x both phases: each
  hue line shows only its hue, white and black, a black line only its partner's dots, one bit 7 a line, at most four
  tints, six distinct levels; rows spelled out from the rule; "none"; the settings string.
- `hgr_paint_editor`: a brushed shade = the filled shade for every pair, level, phase and "none"; undo; the row of six;
  Recent; the session; another pattern dropping it; a colour with itself.
