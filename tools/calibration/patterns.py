#!/usr/bin/env python3
# POM2 Apple II Emulator — calibration disk, pattern table.
# Copyright (C) 2026 VERHILLE Arnaud
# SPDX-License-Identifier: GPL-3.0-or-later
#
# THE single source of every pattern on the calibration disk
# (docs/calibration_disk.md): what each screen shows, and the exact bus cycle
# of every soft-switch access its beam kernel makes. It writes
#
#   patterns.inc   ca65 data the disk's 6502 code compiles at run time:
#                  pattern descriptors, line "kinds" (lists of (cycle,
#                  switch) pairs), line runs, picture command lists, strings
#                  and the 3x5 font;
#   patterns.md    the table docs/calibration_disk.md carries (--doc).
#
# Cycle convention, everywhere: POM2's hpos 0-64 of a 65-cycle line, the
# cycle of the bus ACCESS (the last cycle of LDA/STA abs). HBL = hpos 0-24,
# colour burst states hpos 13-16, first visible byte fetched at hpos 25
# (ColourBurst.h, DEV.md § Beam-racing). A kind's cycle `c` may exceed 64:
# c - 65 on the next line (only the free bench F1 uses that).
#
# Run from anywhere: python3 tools/calibration/patterns.py OUTDIR

import os
import sys

LINES_VIS = 192

# ── soft switches (low byte of $C0xx) ──────────────────────────────────────
GR, TXT, FULL, MIX, P1, P2, LORES, HIRES = 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57
DHGR_ON, AN3_ON = 0x5E, 0x5F          # $C05E DHIRES on (AN3 off), $C05F off
C40, C80 = 0x0C, 0x0D                  # 80COL off / on (write)
ALT_OFF = 0x0E                         # ALTCHAR off (write)
STORE_OFF = 0x00                       # 80STORE off (write)
SWNAME = {GR: "TEXT OFF", TXT: "TEXT ON", FULL: "MIXED OFF", MIX: "MIXED ON",
          P1: "PAGE2 OFF", P2: "PAGE2 ON", LORES: "HIRES OFF", HIRES: "HIRES ON",
          DHGR_ON: "AN3 OFF (DHIRES ON)", AN3_ON: "AN3 ON (DHIRES OFF)",
          C40: "80COL OFF", C80: "80COL ON", ALT_OFF: "ALTCHAR OFF",
          STORE_OFF: "80STORE OFF"}

# Body of a line routine: JSR (6) + body (53) + RTS (6) = 65 cycles; the
# routine for line L starts its JSR at hpos `o` (signed, may sit on line L-1)
# and an access at body cycle b lands on hpos o + 6 + b. b in 3..52, never 51
# (a 1-cycle tail cannot be padded), accesses at least 4 cycles apart.
BODY = 53

# ── HGR colours (even column byte, odd column byte) ─────────────────────────
BK0 = (0x00, 0x00); GRN = (0x2A, 0x55); VIO = (0x55, 0x2A); WH0 = (0x7F, 0x7F)
BK1 = (0x80, 0x80); ORG = (0xAA, 0xD5); BLU = (0xD5, 0xAA); WH1 = (0xFF, 0xFF)

PG_H1, PG_H2, PG_H1AUX, PG_T1, PG_T1AUX = 0, 1, 2, 3, 4

# ── 3x5 font, $20-$5F; rows top to bottom, bit 2 = left pixel ──────────────
FONT = {
    ' ': "000 000 000 000 000", '!': "010 010 010 000 010", '"': "101 101 000 000 000",
    '#': "101 111 101 111 101", '$': "011 110 010 011 110", '%': "101 001 010 100 101",
    '&': "010 101 010 101 011", "'": "010 010 000 000 000", '(': "001 010 010 010 001",
    ')': "100 010 010 010 100", '*': "000 101 010 101 000", '+': "000 010 111 010 000",
    ',': "000 000 000 010 100", '-': "000 000 111 000 000", '.': "000 000 000 000 010",
    '/': "001 001 010 100 100", '0': "111 101 101 101 111", '1': "010 110 010 010 111",
    '2': "111 001 111 100 111", '3': "111 001 111 001 111", '4': "101 101 111 001 001",
    '5': "111 100 111 001 111", '6': "111 100 111 101 111", '7': "111 001 001 010 010",
    '8': "111 101 111 101 111", '9': "111 101 111 001 111", ':': "000 010 000 010 000",
    ';': "000 010 000 010 100", '<': "001 010 100 010 001", '=': "000 111 000 111 000",
    '>': "100 010 001 010 100", '?': "111 001 011 000 010", '@': "010 101 111 100 011",
    'A': "010 101 111 101 101", 'B': "110 101 110 101 110", 'C': "011 100 100 100 011",
    'D': "110 101 101 101 110", 'E': "111 100 110 100 111", 'F': "111 100 110 100 100",
    'G': "011 100 101 101 011", 'H': "101 101 111 101 101", 'I': "111 010 010 010 111",
    'J': "001 001 001 101 010", 'K': "101 101 110 101 101", 'L': "100 100 100 100 111",
    'M': "101 111 111 101 101", 'N': "110 101 101 101 101", 'O': "010 101 101 101 010",
    'P': "110 101 110 100 100", 'Q': "010 101 101 110 011", 'R': "110 101 110 101 101",
    'S': "011 100 010 001 110", 'T': "111 010 010 010 010", 'U': "101 101 101 101 111",
    'V': "101 101 101 101 010", 'W': "101 101 111 111 101", 'X': "101 101 010 101 101",
    'Y': "101 101 010 010 010", 'Z': "111 001 010 100 111", '[': "011 010 010 010 011",
    '\\': "100 100 010 001 001", ']': "110 010 010 010 110", '^': "010 101 000 000 000",
    '_': "000 000 000 000 111",
}


class Kind:
    def __init__(self, accesses, relative=False):
        self.acc = sorted(accesses)
        self.relative = relative

    def key(self):
        return (tuple(self.acc), self.relative)


class Pattern:
    def __init__(self, letter, number, short, title, params, help1, help2,
                 instr, origin=-3, aux=False, hgr2_header=False, text_header=False,
                 bench=False, hook=0, hook_k=0, hook_op=0):
        self.letter, self.number = letter, number
        self.short, self.title, self.params = short, title, params
        self.help1, self.help2, self.instr = help1, help2, instr
        self.o = origin
        self.aux, self.hgr2_header, self.text_header, self.bench = aux, hgr2_header, text_header, bench
        self.hook, self.hook_k, self.hook_op = hook, hook_k, hook_op
        self.kinds = []          # list of Kind
        self.lines = [None] * LINES_VIS   # kind index per visible line (None = plain)
        self.vbl_first = None
        self.vbl_last = None
        self.picture = []        # command list (bytes, may contain label refs)
        self.settles = ""
        self.outcomes = ""

    def kind(self, accesses, relative=False):
        k = Kind(accesses, relative)
        for i, e in enumerate(self.kinds):
            if e.key() == k.key():
                return i
        self.kinds.append(k)
        return len(self.kinds) - 1

    def set_lines(self, y0, y1, accesses):
        if accesses is None:
            for y in range(y0, y1):
                self.lines[y] = None
            return
        k = self.kind(accesses)
        for y in range(y0, y1):
            self.lines[y] = k

    @property
    def ident(self):
        return f"{self.letter}{self.number}"


# ── picture commands (see calib.s, "Picture command lists") ─────────────────
def FILL(pg, y0, y1, x0, x1, col):
    return [0x01, pg, y0, y1, x0, x1, col[0], col[1]]


def SEQ(pg, y0, y1, x0, x1, seq):
    return [0x02, pg, y0, y1, x0, x1, len(seq)] + list(seq)


def HSTR(pg, x, y, s):
    b = s.encode("ascii")
    assert x + len(b) <= 40, s
    return [0x03, pg, x, y, len(b)] + list(b)


def BSTR(pg, x, y, s):
    b = s.encode("ascii")
    return [0x04, pg, x, y, len(b)] + list(b)


def TSTR(pg, col, row, s, inverse=False):
    out = []
    for ch in s:
        c = ord(ch)
        if inverse:
            out.append(c & 0x3F)              # inverse: $00-$3F
        else:
            out.append(c | 0x80)              # normal
    assert col + len(out) <= (80 if pg == 5 else 40), s
    return [0x05, pg, col, row, len(out)] + out


def HMARKS(pg, y0, y1, numbers=True):
    """Ticks every 8 lines (bytes 0 and 39), numbers every 16 inside [y0, y1)
    at bytes 1-3. A double hi-res band gets ticks only, in aux AND main (14
    white dots): the small font's 2-dot strokes would come out coloured at
    14 MHz, and no marking may rely on colour."""
    return [0x06, pg, y0, y1, 1 if numbers else 0]


def TMARKS(pg, r0, r1, style):
    """style 0 = 40-column text, 1 = lo-res blocks, 2 = 80-column text"""
    return [0x07, pg, r0, r1, style]


def CALL(label):
    return [0x08, ("lo", label), ("hi", label)]


SHARED = {}          # label -> command list (shared pictures)


def shared(label, cmds):
    SHARED[label] = cmds + [0x00]
    return CALL(label)


def dot_seq(period_on, period_off, phase=0):
    """Bytes (7 dots each, bit 0 = left dot) of a repeating on/off dot run,
    aligned to dot 0 of byte 0; length = lcm(period, 7) / 7 bytes."""
    period = period_on + period_off
    n = 1
    while (7 * n) % period:
        n += 1
    out = []
    for b in range(n):
        v = 0
        for bit in range(7):
            x = 7 * b + bit + phase
            if (x % period) < period_on:
                v |= 1 << bit
        out.append(v)
    return out


# ── the standard furniture: header strip, marks, bars ──────────────────────
def header_strip(pages):
    cmds = []
    for pg in pages:
        for i, col in enumerate((GRN, VIO, ORG, BLU, WH0)):
            cmds += FILL(pg, 34, 39, 5 + 6 * i, 11 + 6 * i, col)
    return cmds


def std_frame(pages=(PG_H1,), split=False):
    """Header colour strip (lines 34-38) and line marks on each HGR page.
    split: the picture below line 40 is not HGR at the left edge (lo-res,
    text, double hi-res): the header's numbers stop at line 40 instead of
    showing half a "032" above the boundary."""
    label = "pic_std_" + "_".join(str(p) for p in pages) + ("_s" if split else "")
    cmds = header_strip(pages)
    for pg in pages:
        cmds += HMARKS(pg, 0, 40) + HMARKS(pg, 40, 192) if split else HMARKS(pg, 0, 192)
    return shared(label, cmds)


BARS5 = (GRN, VIO, ORG, BLU, WH0)
BARS5_NAMES = "GRN VIO ORG BLU WH0"


def bars5(pg, y0, y1, label):
    cmds = []
    for i, col in enumerate(BARS5):
        cmds += FILL(pg, y0, y1, 5 + 6 * i, 11 + 6 * i, col)
    return shared(label, cmds)


def est(o, text=GR, mixed=FULL, page=P1, hires=HIRES, an3=AN3_ON, col=C40,
        pinned=None):
    """The base state set at line 192 (VBL) every frame: TEXT first (patch
    index 0), then MIXED, PAGE (index 2), HIRES, AN3, 80COL, ALTCHAR off,
    80STORE off, 4 cycles apart from hpos o+9. `pinned` = {switch: hpos}
    overrides where one goes; the others follow 4 cycles after the last."""
    order = [text, mixed, page, hires, an3, col, ALT_OFF, STORE_OFF]
    pinned = pinned or {}
    h = o + 9
    out = []
    for sw in order:
        if sw in pinned:
            h = pinned[sw]
        out.append((h, sw))
        h += 4
    return out


PATTERNS = []


def P(*a, **k):
    p = Pattern(*a, **k)
    PATTERNS.append(p)
    return p


KILL = [(11, TXT), (18, GR)]                         # 0 burst states, trap in


def late(k):
    """k burst states, the LEADING ones missing (TEXT ends inside the window)."""
    off = 16 - k
    return [(off - 4, TXT), (off, GR)]


def early(k):
    """k burst states, the TRAILING ones missing (TEXT starts inside the window)."""
    return [(12 + k, TXT), (22, GR)]


def sweep(h):
    return [(6, TXT), (h, GR)]


def burst_states(accesses_line, text_at_start):
    """POM2's rule (ColourBurst.h): an access at hpos h is seen by the gate
    from state h+1 (kBurstTextLag = 1); burst states hpos 13-16."""
    states = 0
    ev = sorted((h, sw) for h, sw in accesses_line if sw in (GR, TXT))
    for s in range(13, 17):
        t = text_at_start
        for h, sw in ev:
            if h + 1 <= s:
                t = (sw == TXT)
        if not t:
            states += 1
    return states


# ════════════════════════════════════════════════════════════════════════════
#  A — references
# ════════════════════════════════════════════════════════════════════════════
def group_a():
    o = -3
    # A1 HGR colours
    p = P('A', 1, "HGR", "HGR COLOURS", "BK0 GRN VIO WH0 BK1...",
          "8 HGR COLOURS,", "BOTH WHITE/BLACK KINDS", "PHOTO")
    names = ["BK0", "GRN", "VIO", "WH0", "BK1", "ORG", "BLU", "WH1"]
    cols = [BK0, GRN, VIO, WH0, BK1, ORG, BLU, WH1]
    p.picture += std_frame()
    for i, c in enumerate(cols):
        p.picture += FILL(PG_H1, 40, 176, 5 + 4 * i, 9 + 4 * i, c)
        p.picture += HSTR(PG_H1, 5 + 4 * i, 179, names[i])
    p.vbl_first = p.kind(est(o))
    p.settles = ("PalColourEncoder.h: kVOverU, kMonitorSaturation, the latch alignment; "
                 "BurstMonitor.h NTSC hues on the NTSC monitor")
    p.outcomes = ("Hue and saturation of the four colours against POM2's capture; WH0/WH1 and "
                  "BK0/BK1 identical except a half-dot shift (bit 7)")

    # A2 LORES 16
    p = P('A', 2, "LORES", "LORES 16 COLOURS", "HEX 0-F, LEFT TO RIGHT",
          "LORES COLOURS 0-F", "HEX NUMBER UNDER BAR", "PHOTO")
    p.picture += std_frame(split=True)
    p.picture += FILL(PG_T1, 5, 22, 0, 40, BK0)          # lo-res black, margins too
    for c in range(16):
        b = c | (c << 4)
        p.picture += FILL(PG_T1, 5, 22, 5 + 2 * c, 7 + 2 * c, (b, b))
        p.picture += HSTR(PG_H1, 5 + 2 * c, 179, f"{c:X}")
    p.picture += TMARKS(PG_T1, 5, 22, 1)
    p.set_lines(40, 41, [(20, LORES)])
    p.set_lines(176, 177, [(20, HIRES)])
    p.vbl_first = p.kind(est(o))
    p.settles = "PalColourEncoder.h palette (16 colour words), the latch alignment (bit i <-> D(3-i))"
    p.outcomes = "Each bar's hue against POM2; a rotation of the whole sequence = another latch phase"

    # A3 DHGR 16
    p = P('A', 3, "DHGR", "DOUBLE HI-RES 16", "0-F, NEEDS AUX RAM",
          "DHGR COLOURS 0-F", "HEX NUMBER UNDER BAR", "PHOTO", aux=True)
    p.picture += header_strip((PG_H1,)) + HMARKS(PG_H1, 0, 40) + HMARKS(PG_H1, 40, 176, numbers=False) \
        + HMARKS(PG_H1, 176, 192) + HMARKS(PG_H1AUX, 40, 176, numbers=False)
    for c in range(16):
        bits = [((c >> ((i + 1) % 4)) & 1) for i in range(28)]
        def byte(seg):
            v = 0
            for j in range(7):
                v |= bits[seg * 7 + j] << j
            return v
        a0, m0, a1, m1 = byte(0), byte(1), byte(2), byte(3)
        p.picture += FILL(PG_H1AUX, 40, 176, 5 + 2 * c, 7 + 2 * c, (a0, a1))
        p.picture += FILL(PG_H1, 40, 176, 5 + 2 * c, 7 + 2 * c, (m0, m1))
        p.picture += HSTR(PG_H1, 5 + 2 * c, 179, f"{c:X}")
    p.set_lines(40, 41, [(20, DHGR_ON)])
    p.set_lines(176, 177, [(20, AN3_ON)])
    p.vbl_first = p.kind(est(o, col=C80))
    p.settles = "PAL encoder on DHGR words; NTSC DHGR hues on the monitor"
    p.outcomes = "Same reading as A2; DHGR and LORES colour n should match on a real //e"

    # A4 geometry
    p = P('A', 4, "GEOM", "GEOMETRY", "GRID 28 DOTS X 24",
          "WHOLE SCREEN + BEZEL", "COUNT CELLS EACH SIDE", "PHOTO")
    g = []
    g += FILL(PG_H1, 0, 1, 0, 40, WH0)
    g += FILL(PG_H1, 191, 192, 0, 40, WH0)
    g += FILL(PG_H1, 0, 192, 0, 1, (0x03, 0x03))
    g += FILL(PG_H1, 0, 192, 39, 40, (0x60, 0x60))
    for k in range(1, 10):
        g += FILL(PG_H1, 40, 191, 4 * k, 4 * k + 1, (0x03, 0x03))
    for y in (48, 72, 96, 120, 144, 168):
        g += FILL(PG_H1, y, y + 1, 1, 39, WH0)
    g += FILL(PG_H1, 95, 96, 1, 39, WH0)
    g += FILL(PG_H1, 40, 191, 19, 20, (0x40, 0x40))     # dot 139: the centre pair 139-140
    p.picture += header_strip((PG_H1,)) + g + HMARKS(PG_H1, 0, 192)
    p.vbl_first = p.kind(est(o))
    p.settles = "CpuClock.h PAL picture aspect (the dot clock against the line count); overscan per monitor"
    p.outcomes = ("Width of the 280 dots over the height of 192 lines; how many dots/lines the bezel hides "
                  "on each side; centre offset")

    # A5 luminance / bandwidth
    p = P('A', 5, "LUMA", "LUMINANCE, BANDWIDTH", "BANDS OF 16 LINES",
          "ALSO A CLOSE-UP", "BAND NAME ON THE RIGHT", "PHOTO")
    p.picture += std_frame()
    bands = [
        ("1DOT", [0x01]),
        ("1DOT D", [0x81]),
        ("ALT A", [0x55, 0x2A]),
        ("ALT B", [0x2A, 0x55]),
        ("2ON2OFF", dot_seq(2, 2)),
        ("3ON3OFF", dot_seq(3, 3)),
        ("4ON4OFF", dot_seq(4, 4)),
        ("CHECK 1", None),
        ("CHECK 2", None),
    ]
    for i, (name, seq) in enumerate(bands):
        y = 40 + 16 * i
        if seq is not None:
            p.picture += SEQ(PG_H1, y, y + 14, 4, 30, seq)
        elif name == "CHECK 1":
            for yy in range(y, y + 14):
                p.picture += SEQ(PG_H1, yy, yy + 1, 4, 30, [0x55, 0x2A] if yy % 2 == 0 else [0x2A, 0x55])
        else:
            for yy in range(y, y + 14):
                p.picture += SEQ(PG_H1, yy, yy + 1, 4, 30, dot_seq(2, 2, phase=2 * (yy % 2)))
        p.picture += HSTR(PG_H1, 31, y + 2, name)
    p.vbl_first = p.kind(est(o))
    p.settles = ("Apple2Display_OeDemod.cpp kTrapOutStripeContrast (PAL 3.56 MHz trap); the monitor's "
                 "luminance bandwidth and its 3.58/4.43 MHz traps")
    p.outcomes = ("ALT A/B flat grey on PAL (trap in) vs striped; 1DOT visible as dots or smeared; "
                  "the finest bar still resolved")

    # A6 / A7 white windows
    p = P('A', 6, "WIN S", "WHITE WINDOW, SMALL", "28 DOTS X 24 LINES",
          "SAME EXPOSURE AS A7", "COMPARE SIZE, BLACK", "PHOTO")
    p.picture += std_frame() + FILL(PG_H1, 100, 124, 18, 22, WH0)
    p.vbl_first = p.kind(est(o))
    p.settles = "Monitor beam limiting and blooming (no POM2 constant yet: grade F behaviour)"
    p.outcomes = "Black level and size against A7; a size change = the monitor's EHT regulation"

    p = P('A', 7, "WIN L", "WHITE WINDOW, LARGE", "BLACK CROSS INSIDE",
          "SAME EXPOSURE AS A6", "COMPARE SIZE, BLACK", "PHOTO")
    p.picture += std_frame() + FILL(PG_H1, 44, 188, 4, 38, WH0) \
        + FILL(PG_H1, 115, 116, 4, 38, BK0) + FILL(PG_H1, 44, 188, 20, 21, BK0)
    p.vbl_first = p.kind(est(o))
    p.settles = "Monitor beam limiting and blooming (no POM2 constant yet: grade F behaviour)"
    p.outcomes = "Width of the 1-line and 7-dot black gaps (bloom); geometry change against A6"

    # A8 / A9 mixed text
    p = P('A', 8, "MIX40", "MIXED, 40-COLUMN TEXT", "HGR + TEXT ROWS 20-23",
          "CLOSE-UP OF TEXT ROWS", "FRINGES OR CLEAN TEXT?", "PHOTO")
    p.picture += std_frame() + bars5(PG_H1, 40, 160, "pic_bars_40_160")
    p.picture += TMARKS(PG_T1, 20, 24, 0)
    p.picture += TSTR(PG_T1, 5, 20, "MIXED TEXT, 40 COLUMNS, NORMAL")
    p.picture += TSTR(PG_T1, 5, 21, "INVERSE TEXT 0123456789", inverse=True)
    p.picture += TSTR(PG_T1, 5, 22, "ABCDEFGHIJKLMNOPQRSTUVWXYZ #$%&*+")
    p.picture += TSTR(PG_T1, 5, 23, "!!!!!!!!!!..........::::::::::")
    p.vbl_first = p.kind(est(o, mixed=MIX))
    p.settles = ("NTSC: the MIXED band's colour (DEV § Colour burst per scanline, 'NTSC'); PAL: the "
                 "GR+2 latch clear (no chroma under text) and the monitor's cross-colour (palCrossColour)")
    p.outcomes = "Coloured text fringes (burst on, NTSC) or crisp; on PAL any colour in the text = cross-colour"

    p = P('A', 9, "MIX80", "MIXED, 80-COLUMN TEXT", "NEEDS AUX RAM",
          "CLOSE-UP OF TEXT ROWS", "FRINGES OR CLEAN TEXT?", "PHOTO", aux=True)
    p.picture += std_frame() + bars5(PG_H1, 40, 160, "pic_bars_40_160")
    p.picture += TMARKS(5, 20, 24, 2)
    p.picture += TSTR(5, 8, 20, "MIXED TEXT, 80 COLUMNS, NORMAL CHARACTERS AND PUNCTUATION")
    p.picture += TSTR(5, 8, 21, "INVERSE 80 COLUMNS 0123456789", inverse=True)
    p.picture += TSTR(5, 8, 22, "ABCDEFGHIJKLMNOPQRSTUVWXYZ ABCDEFGHIJKLMNOPQRSTUVWXYZ #$%&*+")
    p.picture += TSTR(5, 8, 23, "!!!!!!!!!!!!!!!!!!!!....................::::::::::::::::::::")
    p.vbl_first = p.kind(est(o, mixed=MIX, col=C80))
    p.settles = "As A8, at 80 columns (14 MHz dots: all of them in the chroma band)"
    p.outcomes = "As A8"


# ════════════════════════════════════════════════════════════════════════════
#  B — burst lost after a stable lock
# ════════════════════════════════════════════════════════════════════════════
def bars_body(p):
    p.picture += std_frame() + bars5(PG_H1, 40, 192, "pic_bars_40_192")


B_HELP2 = "FIRST GREY LINE, FIRST COLOUR"


def group_b():
    o = -3
    n = 0
    for start in (64, 65):
        for count in (1, 2, 3, 4, 8, 16, 32):
            n += 1
            par = "EVEN" if start % 2 == 0 else "ODD"
            p = P('B', n, f"-{count}{par[0]}", f"NO BURST, {count} LINE{'S' if count > 1 else ''}",
                  (f"LINES {start}-{start + count - 1}" if count > 1 else f"LINE {start}") + f" T{KILL[0][0]}/{KILL[1][0]}",
                  "LAST GREY LINE, AND", "WHERE COLOUR IS BACK", "PHOTO")
            bars_body(p)
            p.set_lines(start, start + count, KILL)
            p.vbl_first = p.kind(est(o))
            p.settles = ("BurstMonitor.h PalDecoder: detector, killer thresholds, saturation recovery "
                         "(kSatRampLines, kSatThreshold), kCutLines; NTSC killer constants")
            p.outcomes = (f"Colour kept through the {count}-line gap / killed for some lines then back "
                          "(count the lines) / lost to the end of the frame; grey or wrong hue in between")
    p = P('B', 15, "-END", "NO BURST TO THE BOTTOM", "LINES 64-191 T11/18",
          "DOES COLOUR GO AT ONCE", "OR FADE? AT WHICH LINE", "PHOTO")
    bars_body(p)
    p.set_lines(64, 192, KILL)
    p.vbl_first = p.kind(est(o))
    p.settles = "PalDecoder killer ACT time (the 2026-12-02 measurement) on another monitor"
    p.outcomes = "Number of lines between line 64 and the first fully grey line"

    p = P('B', 16, "-VBL", "NO BURST IN VBL ONLY", "TEXT ON IN VBL",
          "IS THE TOP COLOURED", "FROM LINE 0 ON?", "PHOTO")
    bars_body(p)
    p.vbl_first = p.kind(est(o, text=TXT, pinned={TXT: 11}))
    p.vbl_last = p.kind([(30, GR)])
    p.settles = "Whether the monitor needs bursts in vertical blanking (steady-state assumption, BurstMonitor.h)"
    p.outcomes = "Full colour from line 0 = the decoder holds over VBL; a grey/odd top band = it does not"

    p = P('B', 17, "ON96", "BURST BACK AT LINE 96", "VBL+0-95 NO BURST",
          "WHERE DOES COLOUR", "COME BACK, AND HOW?", "PHOTO")
    bars_body(p)
    p.vbl_first = p.kind(est(o, text=TXT, pinned={TXT: 11}))
    p.set_lines(0, 1, [(18, GR)])
    p.set_lines(1, 96, KILL)
    p.settles = "PalDecoder release after a long kill (kOn, kSatRampLines) without a frame of lock"
    p.outcomes = "Lines from 96 to full colour; hue of the first coloured lines (V inverted or not)"


# ════════════════════════════════════════════════════════════════════════════
#  C — partial bursts
# ════════════════════════════════════════════════════════════════════════════
def group_c():
    o = -3
    n = 0
    for k in (3, 2, 1):
        n += 1
        acc = late(k)
        p = P('C', n, f"{k}ST1L", f"{k}-STATE BURST, 1 LINE",
              f"LINE 64 T{acc[0][0]}/{acc[1][0]}", "GREY OR WRONG COLOUR", "BELOW LINE 64?", "PHOTO")
        bars_body(p)
        p.set_lines(64, 65, acc)
        p.vbl_first = p.kind(est(o))
        p.settles = "kVSwitchTauStates, the identification (kIdentLow/High) on isolated lines"
        p.outcomes = "No change / a grey line / inverted (wrong hue) lines, and for how many lines"
    for k in (3, 2, 1):
        n += 1
        acc = late(k)
        p = P('C', n, f"{k}SRUN", f"{k}-STATE BURST TO END",
              f"64-191 T{acc[0][0]}/{acc[1][0]}", "WHAT COLOUR DOES THE", "LOWER PART SHOW?", "PHOTO")
        bars_body(p)
        p.set_lines(64, 192, acc)
        p.vbl_first = p.kind(est(o))
        p.settles = ("kBurstTextLag (3 states normal, 2 killed, 1 inverted on the JVC), A.C.C. "
                     "(kAccDetectStates, kAccPeakLines, kAccLoopLines)")
        p.outcomes = "Normal / grey / V-inverted (orange<->blue-ish swap) / reduced saturation ramp"
    for k in (3, 2, 1):
        n += 1
        acc = late(k)
        p = P('C', n, f"0+{k}ST", f"NO BURST THEN {k} STATE{'S' if k > 1 else ''}",
              f"64 OFF, 65 T{acc[0][0]}/{acc[1][0]}", "LINES BELOW 64: GREY,", "INVERTED OR NORMAL?", "PHOTO")
        bars_body(p)
        p.set_lines(64, 65, KILL)
        p.set_lines(65, 66, acc)
        p.vbl_first = p.kind(est(o))
        p.settles = "The identification after a missing burst followed by a short one (PalDecoder)"
        p.outcomes = "As C1-C3, after a missing line"
    for k in (1, 2, 3):
        n += 1
        acc = early(k)
        p = P('C', n, f"HEAD{k}", f"{k} STATE{'S' if k > 1 else ''}, END CUT",
              f"64-191 T{acc[0][0]}/{acc[1][0]}", "WHAT COLOUR DOES THE", "LOWER PART SHOW?", "PHOTO")
        bars_body(p)
        p.set_lines(64, 192, acc)
        p.vbl_first = p.kind(est(o))
        p.settles = ("The R-Y reversal at the START of the burst (kVSwitchTauStates): the same number of "
                     "states as C4-C6 but at the other end of the window")
        p.outcomes = "Same picture as C4-C6 for the same k = the reversal does not matter; different = it does"
    # sweep, bands
    n += 1
    p = P('C', n, "SWEEP", "TEXT OFF SWEEP 10-18", "T6, OFF H, 4 LINES",
          "BAND = 4 LINES, CUT AT", "THE HPOS ON THE RIGHT", "PHOTO")
    bars_body(p)
    for i, h in enumerate(range(10, 19)):
        y = 44 + 16 * i
        p.set_lines(y, y + 4, sweep(h))
        p.picture += HSTR(PG_H1, 36, y, f"{h}")
    p.vbl_first = p.kind(est(o))
    p.settles = "kBurstTextLag: the hpos where the burst starts to be cut, with 12 lines to recover between bands"
    p.outcomes = "First band that changes = the first cut state; with lag 1: hpos 13 = 3 states"
    for h in range(10, 19):
        n += 1
        acc = sweep(h)
        p = P('C', n, f"SW{h}", f"TEXT OFF AT HPOS {h}",
              f"64-191 T6/{h}", "ONE CUT HPOS PER", "SCREEN, TO THE BOTTOM", "PHOTO")
        bars_body(p)
        p.set_lines(64, 192, acc)
        p.vbl_first = p.kind(est(o))
        p.settles = "kBurstTextLag and the monitor's response per number of states (one per screen)"
        p.outcomes = "With lag 1: 10-12 normal, 13 three states, 14 two, 15 one, 16-18 none"


# ════════════════════════════════════════════════════════════════════════════
#  D — mode-switch seams
# ════════════════════════════════════════════════════════════════════════════
H0 = 30          # band b: seam at hpos H0 + b, b = 0..18 (19 bands of 8 lines)


def group_d():
    o = -5
    n = 0
    # page contents: HGR1 even black odd white; HGR2 even white odd black, both
    # with bit 7 set (delayed); text page even inverse '@' (TEXT white, LORES
    # black) odd '*' ($AA: TEXT black-ish, LORES grey); aux HGR white;
    # aux text black.
    def pages(p, lores_text=False):
        p.picture += std_frame((PG_H1, PG_H2), split=True)
        p.picture += FILL(PG_H1, 40, 192, 4, 35, (0x00, 0x7F))
        p.picture += FILL(PG_H2, 40, 192, 4, 35, (0xFF, 0x80))
        p.picture += FILL(PG_T1, 5, 24, 4, 35, (0x00, 0xAA))

    pairs = [
        ("HR>LR", "HIRES ON > OFF", [(20, HIRES)], LORES, False, False, 1),
        ("LR>HR", "HIRES OFF > ON", [(20, LORES)], HIRES, False, False, 1),
        ("P1>P2", "PAGE2 OFF > ON", [(20, P1)], P2, False, False, 0),
        ("P2>P1", "PAGE2 ON > OFF", [(20, P2)], P1, False, False, 0),
        ("HR>TX", "TEXT OFF > ON", [(4, GR)], TXT, False, False, 0),
        ("TX>HR", "TEXT ON > OFF", [(18, TXT)], GR, False, False, 0),
        ("LR>TX", "LORES > TEXT ON", [(4, GR), (8, LORES)], TXT, False, False, 1),
        ("TX>LR", "TEXT > LORES", [(8, LORES), (18, TXT)], GR, False, False, 0),
        ("HR>DH", "AN3 ON > OFF", [(20, AN3_ON)], DHGR_ON, True, False, 0),
        ("DH>HR", "AN3 OFF > ON", [(20, DHGR_ON)], AN3_ON, True, False, 0),
        ("40>80", "80COL OFF > ON", [(18, TXT), (22, C40)], C80, True, True, 0),
        ("80>40", "80COL ON > OFF", [(18, TXT), (22, C80)], C40, True, True, 2),
    ]
    # What each side of the seam shows: the left = the line's start mode,
    # the right = the mode after the seam (the seam sits in columns 6-24).
    sides = {
        1: ("HGR", "LORES"), 2: ("LORES", "HGR"), 3: ("HGR", "HGR"), 4: ("HGR", "HGR"),
        5: ("HGR", "TEXT"), 6: ("TEXT", "HGR"), 7: ("LORES", "TEXT"), 8: ("TEXT", "LORES"),
        9: ("HGR", "DHGR"), 10: ("DHGR", "HGR"), 11: ("TEXT", "TEXT80"), 12: ("TEXT80", "TEXT"),
    }
    for short, title, start, seam_sw, aux, text80, margin_style in pairs:
        n += 1
        p = P('D', n, short, title, f"SEAM HPOS {H0}-{H0 + 18}",
              "CLOSE-UP: WHICH BYTE", "AT SEAM, LEFTOVER DOT?", "PHOTO",
              origin=o, aux=aux)
        left, right = sides[n]
        pages(p)
        if aux:
            p.picture += FILL(PG_H1AUX, 40, 192, 4, 35, WH0)
            p.picture += FILL(PG_T1AUX, 5, 24, 4, 35, (0xA0, 0xA0))
        if text80:
            p.picture += FILL(PG_T1, 5, 24, 4, 35, (0x20, 0xA0))
        # margins of the text page: lo-res black where it is seen as lo-res
        if left == "LORES":
            p.picture += FILL(PG_T1, 5, 24, 0, 4, BK0) + TMARKS(PG_T1, 5, 24, 1)
        elif left == "TEXT":
            p.picture += TMARKS(PG_T1, 5, 24, 0)
        elif left == "TEXT80":
            p.picture += TMARKS(5, 5, 24, 2)
        if right == "LORES":
            p.picture += FILL(PG_T1, 5, 24, 35, 40, BK0) + FILL(PG_T1, 5, 24, 39, 40, (0x0F, 0x0F))
        elif right in ("TEXT", "TEXT80"):
            p.picture += FILL(PG_T1, 5, 24, 39, 40, (0xAD, 0xAD))
        if "DHGR" in (left, right):                          # ticks in aux too
            p.picture += HMARKS(PG_H1AUX, 40, 192, numbers=False)
        if left == "DHGR":                                   # D10: no numbers in the band
            p.picture += FILL(PG_H1, 42, 192, 1, 4, BK0)
        for b in range(19):
            y = 40 + 8 * b
            p.set_lines(y, y + 8, start + [(H0 + b, seam_sw)])
            if b % 2:
                continue
            lab = f"{H0 + b}"
            if right == "HGR":
                p.picture += HSTR(PG_H1, 36, y, lab) + HSTR(PG_H2, 36, y, lab)
            elif right == "TEXT":
                p.picture += TSTR(PG_T1, 36, 5 + b, lab)
            elif right == "TEXT80":
                p.picture += TSTR(5, 72, 5 + b, lab)
            # (a lo-res or double hi-res right side carries no label: band b
            # is lines 40+8b; the small font would be blocks or colour there)
        p.vbl_first = p.kind(est(o, col=C80 if (aux and not text80) else C40))
        p.settles = ("Apple2Display_Beam.cpp beamColForEvent (the per-kind column offset), the half-dot "
                     "delay at the seam (DEV § Beam-racing, 'A switch's seam is decoded from the dots "
                     "actually sent') — [A] for the //e already for PAGE2/HIRES/TEXT/AN3; here per monitor "
                     "and for the leftover dots")
        p.outcomes = ("The seam column moves one byte per band; the colour of the 1-2 dots at the seam "
                      "against POM2's capture")


# ════════════════════════════════════════════════════════════════════════════
#  E — time
# ════════════════════════════════════════════════════════════════════════════
def group_e():
    o = -3
    n = 0
    for k in (1, 10, 50):
        n += 1
        p = P('E', n, f"TX{k}", f"{k} TEXT FRAME{'S' if k > 1 else ''} PER 100",
              f"THEN {100 - k} COLOUR FRAMES", "FRAMES UNTIL THE", "COLOUR IS FULLY BACK",
              "FILM", text_header=True, hook=1, hook_k=k, hook_op=0)
        bars_body(p)
        p.picture += TMARKS(PG_T1, 0, 24, 0)
        for r in range(5, 24, 2):
            p.picture += TSTR(PG_T1, 5, r, "TEXT FRAME - NO COLOUR BURST")
        p.vbl_first = p.kind(est(o))
        p.settles = ("The monitor's transient after whole frames without burst — BurstMonitor.h models "
                     "steady state only ('Steady-state monitor', grade F)")
        p.outcomes = "Frames (and lines) until full colour after the TEXT frames; whether it ever fades"
    n += 1
    p = P('E', n, "PAGES", "PAGE 1/2 EVERY FRAME", "25 HZ PAL, 30 NTSC",
          "FLICKER, MIXED COLOURS", "THEN A 1/2 S PHOTO", "FILM", hgr2_header=True,
          hook=2, hook_op=2)
    p.picture += std_frame((PG_H1, PG_H2))
    for i, (a, b) in enumerate(((WH0, BK0), (ORG, BLU), (GRN, VIO), (WH0, ORG))):
        p.picture += FILL(PG_H1, 40, 192, 5 + 8 * i, 12 + 8 * i, a)
        p.picture += FILL(PG_H2, 40, 192, 5 + 8 * i, 12 + 8 * i, b)
    p.vbl_first = p.kind(est(o))
    p.settles = "Phosphor persistence and colour mixing (POM2's persistence setting, grade F)"
    p.outcomes = "Visible flicker; the mixed colour of orange/blue and green/violet; the phosphor's decay"
    n += 1
    p = P('E', n, "BAR", "WHITE BAR MOVING DOWN", "8 LINES, 2 LINES/FRAME",
          "TRAIL ABOVE THE BAR", "= SMEAR; ALSO 1/25 S", "FILM", hook=3)
    p.picture += std_frame((PG_H1, PG_H2))
    p.picture += FILL(PG_H2, 40, 192, 4, 38, WH0)
    p.kind([(20, P1)])       # kind 0 = page 1
    p.kind([(20, P2)])       # kind 1 = page 2
    p.set_lines(40, 48, [(20, P2)])
    p.set_lines(48, 192, [(20, P1)])
    p.vbl_first = p.kind(est(o))
    p.settles = "Phosphor persistence / smear of the monitor (POM2 persistence, grade F)"
    p.outcomes = "Length and colour of the trail behind the bar"


# ════════════════════════════════════════════════════════════════════════════
#  F — the free bench
# ════════════════════════════════════════════════════════════════════════════
def group_f():
    p = P('F', 1, "BENCH", "FREE BENCH", "", "UP/DOWN: FIELD",
          "+ - BY 1, < > BY 8", "LOOK", origin=0, bench=True, hgr2_header=True)
    p.picture += std_frame((PG_H1, PG_H2))
    p.picture += bars5(PG_H1, 40, 192, "pic_bars_40_192")
    for i, col in enumerate((BLU, ORG, VIO, GRN, BK0)):
        p.picture += FILL(PG_H2, 40, 192, 5 + 6 * i, 11 + 6 * i, col)
    p.picture += FILL(PG_T1, 5, 24, 4, 38, (0x20, 0xAA))
    p.picture += TMARKS(PG_T1, 5, 24, 0)
    # kind 0 is rebuilt by the 6502 from the live values; kind 1 is the base
    # state, body-relative (its hpos follows the origin the bench picks)
    p.kind([(0, TXT), (0, GR)])     # placeholder, rewritten at run time
    p.vbl_first = p.kind([(3 + 4 * i, sw) for i, sw in
                          enumerate([GR, FULL, P1, HIRES, AN3_ON, C40, ALT_OFF, STORE_OFF])],
                         relative=True)
    p.settles = "Anything: a demo coder's question, answered on the iron and in an emulator in seconds"
    p.outcomes = "Whatever the bench shows; note the six values in the header with the photo"


# ════════════════════════════════════════════════════════════════════════════
#  G — the text band (band_iie.s builds these lines at run time)
# ════════════════════════════════════════════════════════════════════════════
# A band of n TEXT lines ends at line `bottom` - 1 (96, or 192: the band ends
# at line 191) above the bars (96-127) and a colour picture (128-159); the
# colour strip at lines 34-38 stays ABOVE any band of n <= 57. A NEGATIVE
# hpos is on the line above (-2 = hpos 63). The schedules:
#   FULL  first band line TEXT ON at (before ? g : t); the other band lines no
#         access; exit line (`bottom`) TEXT OFF at e.
#   KEPT  first band line: before ? (TEXT ON at g, TEXT ON at t) : TEXT ON at
#         t; the other band lines TEXT OFF at g, TEXT ON at t; exit TEXT OFF
#         at e.
# Every frame the base state at line 192 starts at hpos min(g, e) (the
# origin o = min(g, e) - 9). The two named schedules, the lab's A/B key:
#   A = KEPT g 2, t 19, e 2   B = KEPT g 10, t 19, e 2   (entry after)
BAND_BOTTOM = 96
SCHED_A = dict(kept=True, g=2, t=19, e=2, entry_before=False)
SCHED_B = dict(kept=True, g=10, t=19, e=2, entry_before=False)
# mode byte of a band descriptor (D_BM)
M_KEPT, M_BEFORE, M_COL80, M_FRINGE, M_LAB, M_LOW = 1, 2, 4, 8, 0x10, 0x20


def band(n, kept, g, t, e, entry_before, k=0, bottom=BAND_BOTTOM, fringe=False, col80=False):
    return dict(n=n, kept=kept, g=g, t=t, e=e, entry_before=entry_before, k=k,
                bottom=bottom, fringe=fringe, col80=col80)


def full(n, bottom=BAND_BOTTOM):
    """A run of exactly n burst-less lines: TEXT on at hpos 2 of its first
    line, off at hpos 2 of the line after it."""
    return band(n, False, 2, 19, 2, True, bottom=bottom)


def sched_b(n, g=10, t=19, fringe=False):
    return band(n, True, g, t, 2, False, fringe=fringe)


# THE QUICK TEST: the screens, in order (the code's order; decode_burst.py
# imports this list). id, the band, the question (colour or fringes), title,
# and the two lines of instruction shown above the picture.
QUICK = [
    ("REF", full(0), "REFERENCE, NO BAND"),
    ("F1", full(1), "FULL TEXT, 1 LINE"),
    ("F2", full(2), "FULL TEXT, 2 LINES"),
    ("F3", full(3), "FULL TEXT, 3 LINES"),
    ("F4", full(4), "FULL TEXT, 4 LINES"),
    ("F8", full(8), "FULL TEXT, 8 LINES"),
    ("F16", full(16), "FULL TEXT, 16 LINES"),
    ("F17", full(17), "FULL TEXT, 17 LINES"),
    ("B40", sched_b(40), "SCHEDULE B, 40 LINES"),
    ("B15", sched_b(40, t=15), "B, TEXT ON AT HPOS 15"),
    ("B16", sched_b(40, t=16), "B, TEXT ON AT HPOS 16"),
    ("L17", full(17, bottom=192), "17 LINES AT THE BOTTOM"),
    ("AT", band(40, True, 2, 19, 2, False, fringe=True), "A: FRINGES ON TEXT?"),
    ("BT", sched_b(40, fringe=True), "B: FRINGES ON TEXT?"),
    ("B6T", sched_b(40, g=6, fringe=True), "B, OFF AT 6: FRINGES?"),
]
# More fixed screens, not in the quick test.
G_EXTRA = [
    ("B8T", sched_b(40, g=8, fringe=True), "B, OFF AT 8: FRINGES?"),
    ("A80", band(40, True, 2, 19, 2, False, fringe=True, col80=True), "A, 80 COLUMNS"),
    ("B80", band(40, True, 10, 19, 2, False, fringe=True, col80=True), "B, 80 COLUMNS"),
]
LAB_DEFAULT = band(13, False, 2, 19, 2, True)


def band_lines(b):
    """{line: [(hpos, switch)]} of a band, the base at line 192 excluded."""
    out = {}
    n, g, t, e = b["n"], b["g"], b["t"], b["e"]
    if n == 0:
        return out
    first = b["bottom"] - n
    for y in range(first, b["bottom"]):
        if y == first:
            if b["kept"]:
                out[y] = [(g, TXT), (t, TXT)] if b["entry_before"] else [(t, TXT)]
            else:
                out[y] = [(g if b["entry_before"] else t, TXT)]
        elif b["kept"]:
            out[y] = [(g, GR), (t, TXT)]
    if b["bottom"] < LINES_VIS:
        out[b["bottom"]] = [(e, GR)]
    return out


def band_origin(b):
    return min(b["g"], b["e"]) - 9


def band_mode(b, lab=False):
    return ((M_KEPT if b["kept"] else 0) | (M_BEFORE if b["entry_before"] else 0)
            | (M_COL80 if b["col80"] else 0) | (M_FRINGE if b["fringe"] else 0)
            | (M_LAB if lab else 0) | (M_LOW if b["bottom"] == 192 else 0))


def band_picture(col80):
    """The shared picture: strip and marks, the text rows 4-11 and 21-23
    (fine strokes, normal and inverse), the bars at 96-127, colour blocks at
    128-159."""
    cmds = std_frame()
    rows = [('I', 'I', False), ('I', 'I', True), ('M', 'W', False), ('M', 'W', True),
            ('/', '/', False), ('/', '/', True), ('I', ' ', False), ('M', 'W', True)]
    # rows 4-11 hold a band ending at line 95, rows 21-23 one ending at 191
    for r, (a, c, inv) in list(zip(range(4, 12), rows)) + list(zip(range(21, 24), rows[5:])):
        conv = (lambda ch: ord(ch) & 0x3F) if inv else (lambda ch: ord(ch) | 0x80)
        cmds += FILL(PG_T1, r, r + 1, 4, 39, (conv(a), conv(c)))
        if col80:
            cmds += FILL(PG_T1AUX, r, r + 1, 4, 39, (conv(a), conv(c)))
    cmds += TMARKS(5 if col80 else PG_T1, 4, 12, 2 if col80 else 0)
    if not col80:
        cmds += TMARKS(PG_T1, 21, 24, 0)
    cmds += bars5(PG_H1, 96, 128, "pic_bars_96_128")
    blocks = []
    for col in (ORG, BLU, GRN, VIO):
        blocks += [col[0], col[1], col[0], col[1]]
    cmds += SEQ(PG_H1, 128, 144, 4, 36, blocks)
    blocks = blocks[8:] + blocks[:8]
    cmds += SEQ(PG_H1, 144, 160, 4, 36, blocks)
    return cmds


def group_g():
    def make(num, ident, b, title, lab=False):
        instr = "LOOK" if lab else "PHOTO"
        if lab:
            params, h1, h2 = "LIVE: KEYS BELOW", "UP DN FIELD + - < >", "S A/B R FILM H HOLD"
        elif b["fringe"]:
            params, h1, h2 = "CLOSE-UP OF THE TEXT", "LOOK AT THE TEXT BAND,", "CLOSE TO THE SCREEN"
        elif b["bottom"] == 192:
            params, h1, h2 = "PHOTO BARS AND STRIP", "JUDGE THE BARS AND THE", "STRIP ABOVE THE TEXT"
        else:
            params, h1, h2 = "PHOTO BARS AND STRIP", "JUDGE THE BARS BELOW", "AND THE STRIP ABOVE"
        p = P('G', num, ident, title, params, h1, h2, instr, origin=band_origin(b),
              aux=b["col80"], hook=4 if lab else 0)
        p.band = b
        p.band_mode = band_mode(b, lab)
        p.pic_label = "pic_gband80" if b["col80"] else "pic_gband"
        p.vbl_first = 3            # band_iie.s: kind 3 is the base state
        p.settles = ("BurstMonitor.h: the killer, identification and recovery after burst-less "
                     "runs; ColourBurst.h kBurstTextLag, the trap clock (docs § G)")
        return p
    make(1, "LAB", LAB_DEFAULT, "TEXT BAND LAB", lab=True)
    for i, (ident, b, title) in enumerate(QUICK + G_EXTRA):
        make(2 + i, ident, b, title)
    if "pic_gband" not in SHARED:
        SHARED["pic_gband"] = band_picture(False) + [0x00]
        SHARED["pic_gband80"] = band_picture(True) + [0x00]


# ── validation ─────────────────────────────────────────────────────────────
def validate_band(p):
    b = p.band
    assert 0 <= b["n"] <= 60 and -2 <= b["g"] <= 16 and -2 <= b["e"] <= 16, p.ident
    assert 14 <= b["t"] <= 24 and b["t"] >= b["g"] + 4 and 0 <= b["k"] <= 16, p.ident
    assert b["n"] <= b["bottom"] - 36, p.ident
    o = band_origin(b)
    lines = band_lines(b)
    for acc in lines.values():
        offs = sorted(h - o - 6 for h, sw in acc)
        for x in offs:
            assert 3 <= x <= 52 and x != 51, (p.ident, acc)
        for a, c in zip(offs, offs[1:]):
            assert c - a >= 4, (p.ident, acc)
    assert len(p.short) <= 5, p.short
    for s in (p.title, p.params, p.help1, p.help2):
        assert len(s) <= 22, (p.ident, s)


def validate(p):
    if getattr(p, "band", None) is not None:
        return validate_band(p)
    for ki, k in enumerate(p.kinds):
        if p.bench and ki == 0:
            continue
        offs = []
        for c, sw in k.acc:
            b = c if k.relative else c - p.o - 6
            offs.append(b)
        offs.sort()
        for b in offs:
            assert 3 <= b <= 52 and b != 51, (p.ident, ki, k.acc, b)
        for a, b in zip(offs, offs[1:]):
            assert b - a >= 4, (p.ident, ki, k.acc)
        if not k.relative:
            for c, sw in k.acc:
                assert 0 <= c <= 64, (p.ident, c)
    assert p.vbl_first is not None, p.ident
    assert len(p.short) <= 5, p.short
    for s in (p.title, p.params, p.help1, p.help2):
        assert len(s) <= 22, (p.ident, s)


def build():
    PATTERNS.clear()
    SHARED.clear()
    group_a(); group_b(); group_c(); group_d(); group_e(); group_f(); group_g()
    for p in PATTERNS:
        validate(p)
    return PATTERNS


# ── output: ca65 include ───────────────────────────────────────────────────
def emit_bytes(lines, data, per=16):
    for i in range(0, len(data), per):
        chunk = data[i:i + per]
        parts = []
        for v in chunk:
            if isinstance(v, tuple):
                parts.append(f"{'<' if v[0] == 'lo' else '>'}{v[1]}")
            else:
                parts.append(f"${v & 0xFF:02X}")
        lines.append("        .byte " + ",".join(parts))


INSTR = {"PHOTO": 0, "FILM": 1, "LOOK": 2}
STRPOOL = {}


def pool(text):
    """Strings are pooled: the same help line is stored once."""
    if text not in STRPOOL:
        STRPOOL[text] = f"sp_{len(STRPOOL)}"
    return STRPOOL[text]


def write_inc(path):
    pats = build()
    STRPOOL.clear()
    L = ["; GENERATED by tools/calibration/patterns.py — do not edit.", ""]
    L.append(f"PATTERN_COUNT = {len(pats)}")
    gi = [i for i, p in enumerate(pats) if p.letter == 'G']
    L.append(f"G_FIRST = {gi[0]}")                 # G1, the lab; G2.. the quick test
    L.append(f"G_COUNT = {len(gi)}")
    L.append(f"QUICK_N = {len(QUICK)}")
    # groups
    letters = sorted(set(p.letter for p in pats))
    L.append("group_letters:")
    emit_bytes(L, [ord(c) for c in letters] + [0])
    starts, counts = [], []
    for c in letters:
        idx = [i for i, p in enumerate(pats) if p.letter == c]
        starts.append(idx[0]); counts.append(len(idx))
    L.append("group_start:")
    emit_bytes(L, starts)
    L.append("group_count:")
    emit_bytes(L, counts)
    L.append("pattab_lo:")
    L.append("        .byte " + ",".join(f"<pat_{p.ident}" for p in pats))
    L.append("pattab_hi:")
    L.append("        .byte " + ",".join(f">pat_{p.ident}" for p in pats))
    for p in pats:
        flags = (1 if p.aux else 0) | (2 if p.hgr2_header else 0) | (4 if p.text_header else 0) \
            | (8 if p.bench else 0) | (INSTR[p.instr] << 4) \
            | (0x40 if getattr(p, "band", None) is not None else 0)
        L.append(f"pat_{p.ident}:")
        emit_bytes(L, [ord(p.letter), p.number, flags, p.o & 0xFF, p.hook, p.hook_k, p.hook_op,
                       p.vbl_first, 0xFF if p.vbl_last is None else p.vbl_last, len(p.kinds)])
        pic = getattr(p, "pic_label", None) or f"pic_{p.ident}"
        L.append(f"        .addr {pic}, str_{p.ident}, kinds_{p.ident}, runs_{p.ident}")
        if getattr(p, "band", None) is not None:      # D_BN.. (band_iie.s)
            b = p.band
            emit_bytes(L, [b["n"], p.band_mode, b["g"] & 0xFF, b["t"], b["e"] & 0xFF, b["k"]])
        entry = f"{p.ident:<3} {p.short:<5} {p.instr[0]}" + ("*" if p.aux else " ")
        assert len(entry) == 12, entry
        L.append(f"str_{p.ident}:")
        L.append("        .addr " + ", ".join(pool(x) for x in (p.title, p.params, p.help1, p.help2, entry)))
        L.append(f"kinds_{p.ident}:")
        for k in p.kinds:
            data = [len(k.acc) | (0x80 if k.relative else 0)]
            for c, sw in k.acc:
                data += [c & 0xFF, sw]
            emit_bytes(L, data)
        L.append(f"runs_{p.ident}:")
        runs = []
        y = 0
        while y < LINES_VIS:
            k = p.lines[y]
            n = 1
            while y + n < LINES_VIS and p.lines[y + n] == k and n < 255:
                n += 1
            runs += [n, 0xFF if k is None else k]
            y += n
        emit_bytes(L, runs)
        if not getattr(p, "pic_label", None):
            L.append(f"pic_{p.ident}:")
            emit_bytes(L, p.picture + [0x00])
    for text, label in STRPOOL.items():
        L.append(f"{label}:")
        emit_bytes(L, [len(text)] + list(text.encode("ascii")))
    for label, cmds in SHARED.items():
        L.append(f"{label}:")
        emit_bytes(L, cmds)
    L.append("font35:")
    data = []
    for c in range(0x20, 0x60):
        rows = FONT.get(chr(c), "000 000 000 000 000").split()
        data += [int(r, 2) for r in rows]
    emit_bytes(L, data, per=15)
    with open(path, "w") as f:
        f.write("\n".join(L) + "\n")


# ── output: the documentation table ────────────────────────────────────────
def hp(h):
    return f"{h}" if h < 65 else f"{h - 65}+1L"


def band_doc_row(p):
    b = p.band
    if p.band_mode & M_LAB:
        return (f"| {p.ident} | look | {p.title} | min(g,e)-9 | live (see § G1); starts as "
                f"n {b['n']} FULL g {b['g']} t {b['t']} e {b['e']} entry before | live, on screen |")
    lines = band_lines(b)
    hs = lambda h: f"{h}" if h >= 0 else f"{h + 65} of the line above"
    segs = []
    ys = sorted(lines)
    y = 0
    while y < len(ys):
        z = y
        while z + 1 < len(ys) and ys[z + 1] == ys[z] + 1 and lines[ys[z + 1]] == lines[ys[y]]:
            z += 1
        acc = ", ".join(f"{hs(h)} {SWNAME[sw]}" for h, sw in lines[ys[y]])
        segs.append(f"{ys[y]}-{ys[z]}: {acc}" if z > y else f"{ys[y]}: {acc}")
        y = z + 1
    m = min(b["g"], b["e"])
    segs.append(f"192: base from {hs(m)}" + (" with 80COL ON" if b["col80"] else ""))
    t = False
    runs = []
    for yy in range(LINES_VIS):
        acc = lines.get(yy, [])
        runs.append(burst_states(acc, t))
        for c, sw in sorted(acc):
            if sw in (GR, TXT):
                t = sw == TXT
    bs = []
    y = 0
    while y < LINES_VIS:
        n = 1
        while y + n < LINES_VIS and runs[y + n] == runs[y]:
            n += 1
        bs.append(f"{y}-{y + n - 1}: {runs[y]}" if n > 1 else f"{y}: {runs[y]}")
        y += n
    if all(r == 4 for r in runs):
        bs = ["all 4"]
    if b["bottom"] == 192:
        bs.append("192: 4")
    q = "fringes" if b["fringe"] else "colour"
    return (f"| {p.ident} | {p.instr.lower()} | {p.title} ({q}) | {band_origin(b)} | "
            f"{'; '.join(segs)} | {'; '.join(bs)} |")


def write_doc(path):
    pats = build()
    out = ["| ID | Do | Title | o | Switch accesses (line: hpos switch) | Burst states per line (POM2 rule) |",
           "|---|---|---|---|---|---|"]
    for p in pats:
        if p.bench:
            out.append(f"| {p.ident} | {p.instr.lower()} | {p.title} | h1-9 | live (see § F1) | live |")
            continue
        if getattr(p, "band", None) is not None:
            out.append(band_doc_row(p))
            continue
        # visible runs (a D pattern's 19 bands written once, with b)
        segs = []
        y = 0
        if p.letter == 'D':
            k0 = p.kinds[p.lines[40]].acc
            fixed = ", ".join(f"{hp(c)} {SWNAME[sw]}" for c, sw in k0[:-1])
            segs.append(f"band b = lines 40+8b to 47+8b, b = 0-18: {fixed}, {H0}+b {SWNAME[k0[-1][1]]}")
            y = LINES_VIS
        while y < LINES_VIS:
            k = p.lines[y]
            n = 1
            while y + n < LINES_VIS and p.lines[y + n] == k:
                n += 1
            if k is not None:
                acc = ", ".join(f"{hp(c)} {SWNAME[sw]}" for c, sw in p.kinds[k].acc)
                segs.append(f"{y}-{y + n - 1}: {acc}" if n > 1 else f"{y}: {acc}")
            y += n
        base = est(p.o)
        acc = p.kinds[p.vbl_first].acc
        if sorted(acc) == sorted(base):
            segs.append(f"192: base")
        else:
            diff = [(c, sw) for c, sw in acc if (c, sw) not in base]
            segs.append("192: base but " + ", ".join(f"{hp(c)} {SWNAME[sw]}" for c, sw in diff))
        if p.vbl_last is not None:
            vl = ", ".join(f"{hp(c)} {SWNAME[sw]}" for c, sw in p.kinds[p.vbl_last].acc)
            segs.append(f"last VBL line: {vl}")
        if p.hook == 1:
            segs.append(f"(hook: line 192's TEXT access is ON in {p.hook_k} frames of 100: "
                        "those frames carry no burst on any line, VBL included)")
        if p.hook == 2:
            segs.append("(hook: line 192's PAGE2 access alternates every frame)")
        if p.hook == 3:
            segs.append("(hook: the 8 page-2 lines move down 2 lines a frame, 40-191, wrapping)")
        # burst states for the lines with TEXT edges
        bs = []
        text_end = False
        prev_text = False
        # state at start of frame: after line 192's TEXT access
        vtxt = [sw for c, sw in p.kinds[p.vbl_first].acc if sw in (GR, TXT)]
        t0 = (vtxt[-1] == TXT) if vtxt else False
        if p.vbl_last is not None:
            vl = [sw for c, sw in p.kinds[p.vbl_last].acc if sw in (GR, TXT)]
            if vl:
                t0 = vl[-1] == TXT
        t = t0
        runs = []
        for y in range(LINES_VIS):
            k = p.lines[y]
            acc = p.kinds[k].acc if k is not None else []
            st = burst_states(acc, t)
            for c, sw in acc:
                if sw in (GR, TXT):
                    t = sw == TXT
            runs.append(st)
        y = 0
        while y < LINES_VIS:
            n = 1
            while y + n < LINES_VIS and runs[y + n] == runs[y]:
                n += 1
            if runs[y] != 4 or n < LINES_VIS:
                bs.append(f"{y}-{y + n - 1}: {runs[y]}" if n > 1 else f"{y}: {runs[y]}")
            y += n
        if all(r == 4 for r in runs):
            bs = ["all 4"]
        out.append(f"| {p.ident} | {p.instr.lower()} | {p.title} | {p.o} | {'; '.join(segs)} | {'; '.join(bs)} |")
    with open(path, "w") as f:
        f.write("\n".join(out) + "\n")


if __name__ == "__main__":
    outdir = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(outdir, exist_ok=True)
    write_inc(os.path.join(outdir, "patterns.inc"))
    write_doc(os.path.join(outdir, "patterns.md"))
    print(f"{len(PATTERNS)} patterns -> {outdir}")
