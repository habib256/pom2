# Floating bus and video-scanner address

What an undriven `$C0xx` read returns, and the evidence for the scanner address
on a ][/][+ and on a //e.

Files: `src/Memory.{h,cpp}` (`Memory::floatingBus`), `src/MemoryVideoLog.cpp`

## Contract

- Every undriven `$C0xx` read returns the byte the video scanner is fetching,
  including soft switches whose side effect happens on the read
  ([soft switches](memory-soft-switches.md)) (MAME `apple2.cpp do_io`).
- A hard 0 there hangs vapor-lock poll loops: DROL's cut-scene spins on `LDA
  $C050 / CMP #$80` (three consecutive scanner reads through a display soft
  switch). LinApple had that hang; AppleWin 1.13.0 fixed it with the floating
  bus. Pinned `vapor_lock` §(d).
- `Memory::floatingBus` is a verbatim port of MAME `apple2video.cpp`
  `scanner_address`, checked against Sather's printed maps and a real //e
  (below).
- On a ][/][+ the HBL address has A12 set in TEXT/LORES. On a //e it does not:
  `if (!iieMode && h_clock < 25)`.

The vapor lock, in Sather's own code (*Understanding the Apple IIe*, p. 5-10):
*"If you zero out all scanned memory except for the bytes in the blanking
period preceding a given horizontal display line, you can detect the beginning
of that horizontal scan with the following loop"*

```
PAGE1  EQU  $C054
WAIT   LDA  PAGE1
       BPL  WAIT
```

`vapor_lock` and DROL's loop both take this shape.

## ][ and ][+: Sather, *Understanding the Apple II* (Quality Software, 1983)

**Figure 5.6, p. 5-11** (TEXT/LORES: HBL base and display base of all 32
character rows, pages 1 and 2) and **Figure 5.9, p. 5-45** (HIRES, per
scanline). POM2 reproduces **every value in both**, plus the five rules p. 5-11
states above its table:

1. HBL is A12 in TEXT/LORES, so HBL and HBL' memory are disjoint. *"This is not
   true in HIRES mode"*: Figure 5.9 shows the overlap (HBL base `$2068` against
   display base `$2000`, inside the same page).
2. HBL scanned memory begins **`$18` bytes before** display scanned memory
   **plus `$1000`**, with a 128-byte-segment wraparound.
3. *"The first address of HBL is always addressed twice consecutively, because
   H0-H5 is in the all zero state for two consecutive scans"*: MAME's `h_clock
   - (h_clock > 0)`, and the long cycle's second LD194 pulse.
4. In VBL, V3 and V4 are both true and the horizontal offset sum becomes
   H5-H4-H3 **minus 0100** (against H4-H3-H2 **minus 0011** at the top of the
   screen): *"$400 minus $8 gives $478; not $3F8."*
5. Horizontal scanning wraps at the 128-byte boundary: the address before
   `$400` is `$47F` in VBL and **`$147F`** outside it.

Footnote of the figure: 32 rows per frame, each scanned 8 consecutive times
except the last, scanned **14** (24x8 + 7x8 + 14 = 262).

Pinned `video_scanner_sather`, which probes the bus by walking a marker through
RAM rather than reimplementing the formula.

**Erratum in Sather: do not "correct" POM2 toward it.** Rule 2's printed
Applesoft sequence ends `30 HBL = HBL+1024`. It must be **+4096**: the prose one
line above says "plus `$1000`", and the table settles it. Row 0 has BASE `$400`
and HBL `$1468`; `$400 - 24` wrapped to `$468` plus 1024 would be `$868` (text
page 2), which is not what is printed. POM2 and MAME set A12 and are right.

## //e: Sather, *Understanding the Apple IIe* (1985)

§ TEXT/LORES Scanning, **p. 5-10**: *"In TEXT/LORES, A15, A14, A13, and A12
equivalents are false (low, ground, zip). The A10 equivalent is (80STORE' .
PAGE2)', and the A11 equivalent is 80STORE' . PAGE2."* No A12 term, and the
A10/A11 pair is POM2's `Page2 = page2 && !80store` base select. The table at the
foot of the page:

| State | Base |
|---|---|
| `PAGE 1` | `$0400-$07FF` |
| `PAGE 2, 80STORE` | `$0400-$07FF` |
| `PAGE 2, 80STORE'` | `$0800-$0BFF` |

Second confirmation: the two editions differ as the hardware does. The 1983 rule
reads "… **plus `$1000`**" with a three-step Applesoft sequence; the 1985 rule
reads *"HBL scanned memory begins `$18` bytes before display scanned memory"*,
and its sequence has two steps (no `30 HBL = HBL+1024`), since a //e has no A12
image to add. Asserted by `video_scanner_sather`.

## //e: measured

`floating_bus_measured` matches POM2's floating bus against 250 bytes READ OFF a
real PAL //e rev B: a program fills HGR and text page 1 with their own addresses
and samples `$C070` on every cycle of three windows ([A] S. Champailler, Accurapple
`composite/video_scanner/vidscan.s` @ 69f45f3; only the numbers are used). They
cover the end of an HGR line into the next line's doubled HBL address, the
absence of A12 on a //e, a MIXED text row after line 159, and the VBL after line
191 scanning HIRES addresses again.

One recorded byte differs from RAM (`26` for `25`), unexplained, so it is a
wildcard. Run as a ][+ the MIXED windows fail: the test's negative control.
