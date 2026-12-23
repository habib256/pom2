#!/usr/bin/env python3
# POM2 Apple II Emulator — calibration disk for the Apple //c, pattern table.
# Copyright (C) 2026 VERHILLE Arnaud
# SPDX-License-Identifier: GPL-3.0-or-later
#
# THE single source of every screen on the //c calibration disk
# (docs/calibration_disk_iic.md), the //c twin of patterns.py (whose helpers,
# picture commands and //e patterns it reuses). It writes
#
#   patterns_iic.inc   ca65 data for calib_iic.s: descriptors, line kinds,
#                      line runs, pictures, strings, the contents layout, the
#                      reel's 24 one-shot sequences and the timed probe lists
#                      the results page runs;
#   patterns_iic.md    the table docs/calibration_disk_iic.md carries.
#
# Cycle convention as in patterns.py: POM2's hpos 0-64, the cycle of the bus
# ACCESS. A one-shot or probe entry is placed at T cycles after the first
# cycle of PRE, which the lock starts at line 192 hpos 4 (machine_iic.s):
#     T = f * F + ((L - 192) mod lines) * 65 + h - 4
# (f = 0 is the first time line L comes after that point).
#
# Run from anywhere: python3 tools/calibration/patterns_iic.py OUTDIR

import copy
import os
import sys

sys.dont_write_bytecode = True           # no __pycache__ in the tree
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import patterns as E                      # noqa: E402

LINES_VIS = 192
GR, TXT, FULL, MIX, P1, P2, LORES, HIRES = E.GR, E.TXT, E.FULL, E.MIX, E.P1, E.P2, E.LORES, E.HIRES
AN3_LO, AN3_HI = E.DHGR_ON, E.AN3_ON     # $C05E (DHIRES on), $C05F (DHIRES off)
C40, C80 = E.C40, E.C80
ALT_OFF, ALT_ON = 0x0E, 0x0F
STORE_OFF, STORE_ON = 0x00, 0x01
AN2_OFF, AN2_ON = 0x5C, 0x5D
SWNAME = dict(E.SWNAME)
SWNAME.update({ALT_ON: "ALTCHAR ON", STORE_ON: "80STORE ON", AN2_OFF: "AN2 OFF ($C05C)",
               AN2_ON: "AN2 ON ($C05D)"})
SHORTSW = {GR: "TX0", TXT: "TX1", FULL: "MX0", MIX: "MX1", P1: "PG1", P2: "PG2", LORES: "LR",
           HIRES: "HR", AN3_LO: "5E", AN3_HI: "5F", C40: "C0C", C80: "C0D", ALT_OFF: "AC0",
           ALT_ON: "AC1", STORE_OFF: "ST0", STORE_ON: "ST1", AN2_OFF: "5C", AN2_ON: "5D"}

PG_H1, PG_H2, PG_H1AUX, PG_T1, PG_T1AUX, PG_T80, PG_H2AUX = 0, 1, 2, 3, 4, 5, 6
FILL, SEQ, HSTR, BSTR, TSTR, HMARKS, TMARKS = E.FILL, E.SEQ, E.HSTR, E.BSTR, E.TSTR, E.HMARKS, E.TMARKS

def COPY(pg, src, y0, y1, x0=0, x1=40):
    """//c build only (draw.s c_iic): bytes x0..x1-1 of row/line src copied to
    rows/lines y0..y1-1 of page pg (5 = both halves of 80-column text)."""
    return [0x09, pg, src, y0, y1, x0, x1]


def RAMP(pg, col, row, n, start, step=1, stride=1):
    """//c build only: n bytes start, start+step, ... at col, col+stride, ..."""
    return [0x0A, pg, col, row, n, start & 0xFF, step & 0xFF, stride]


FRAME = {0: 20280, 1: 17030}          # st_std 0 = PAL, 1 = NTSC
LINES = {0: 312, 1: 262}

INSTR = {"PHOTO": 0, "FILM": 1, "LOOK": 2}

# ── descriptor extension (offsets 18-20, read only by the //c build) ─────────
X_SPECIAL = 1        # a text screen run by a 6502 handler (no kernel)
X_REEL = 2           # the A-03 reel: one pattern, 24 one-shot cases
X_POWERON = 4        # M1: the header's third row is the boot's status
SPC_RESTORE, SPC_RESULTS, SPC_SERIAL, SPC_COUNTER = 0, 1, 2, 3
LATCH = {None: 0xFF, (0, 0): 0, (0, 1): 1, (1, 0): 2, (1, 1): 3}


class Pat(E.Pattern):
    def __init__(self, letter, number, short, title, params, help1, help2, instr, **kw):
        xflags = kw.pop("xflags", 0)
        special = kw.pop("special", 0)
        super().__init__(letter, number, short, title, params, help1, help2, instr, **kw)
        self.xflags, self.special = xflags, special
        self.latch = None            # expected adapter latch during the steady picture
        self.spec = ""               # the //c specification's question IDs
        self.same_as = ""            # the //e screen it repeats


PATS = []


def P(*a, **k):
    p = Pat(*a, **k)
    PATS.append(p)
    return p


# ════════════════════════════════════════════════════════════════════════════
#  Band planner: a screen as horizontal bands, each in one video mode; every
#  switch the bands need, placed in the line's HBL (hpos 6-22), and the
#  adapter's latch re-clocked once a frame in VBL. Policy: an AN3 rising edge
#  ($C05F) happens only with 80COL ON, so the latch stays COL140 — except
#  the two clock edges of the VBL latch sequence, which set the latch the
#  screen asks for. A screen whose latch is not COL140 keeps AN3 low (no
#  edge) through the whole display.
# ════════════════════════════════════════════════════════════════════════════
MODES = {
    #          text hires an3hi col80
    "HGR":     (0, 1, 1, 0),   # colour HGR (on the adapter: the LCM rule)
    "HGRM":    (0, 1, 0, 0),   # HGR with AN3 off, 80COL off (adapter: mono)
    "DHGR":    (0, 1, 0, 1),
    "LORES":   (0, 0, 1, 0),
    "DLORES":  (0, 0, 0, 1),
    "LORES7M": (0, 0, 0, 0),   # DHIRES on, 80COL off, LORES: the //e's 7M LORES
    "TEXT40":  (1, 1, 1, 0),
    "TEXT80":  (1, 1, 1, 1),
    "TEXT40D": (1, 1, 0, 0),   # TEXT with DHIRES on (A-10b)
}


class Band:
    def __init__(self, y, mode, alt=False, page2=False):
        self.y, self.mode, self.alt, self.page2 = y, mode, alt, page2
        self.text, self.hires, self.an3hi, self.col80 = MODES[mode]


def plan(p, bands, latch, mixed=False, extras=None, o=-3, allow_edges=False):
    """Fill p's kinds from the band list (sorted, first at y 0). latch: None
    (never clocked: M1) or (a, b), 80COL at the first and second edge."""
    assert bands[0].y == 0
    p.o = o
    p.latch = latch
    b0 = bands[0]
    vf = []
    if latch is not None:
        a, b = latch
        vf = [AN3_LO, C80 if a else C40, AN3_HI, AN3_LO, C80 if b else C40, AN3_HI]
        if not b0.an3hi:
            vf.append(AN3_LO)
    else:
        assert not b0.an3hi or all(bd.an3hi for bd in bands), "no latch: AN3 may not rise"
        if not b0.an3hi:
            vf = [AN3_LO]
    vl = [C80 if b0.col80 else C40, TXT if b0.text else GR, MIX if mixed else FULL,
          P2 if b0.page2 else P1, HIRES if b0.hires else LORES, ALT_ON if b0.alt else ALT_OFF,
          STORE_OFF]
    p.vbl_first = p.kind([(o + 9 + 4 * i, sw) for i, sw in enumerate(vf)] or [(o + 9, P1)])
    p.vbl_last = p.kind([(o + 9 + 4 * i, sw) for i, sw in enumerate(vl)])
    lines = {}
    prev = b0
    for bd in bands[1:]:
        acc = []
        col = prev.col80
        if bd.an3hi and not prev.an3hi:
            assert allow_edges or latch == (1, 1), (p.ident, "AN3 rises in the display")
            if not col:
                acc.append(C80)
                col = 1
            acc.append(AN3_HI)
        elif prev.an3hi and not bd.an3hi:
            acc.append(AN3_LO)
        if bd.col80 != col:
            acc.append(C80 if bd.col80 else C40)
        if bd.text != prev.text:
            acc.append(TXT if bd.text else GR)
        if bd.hires != prev.hires:
            acc.append(HIRES if bd.hires else LORES)
        if bd.page2 != prev.page2:
            acc.append(P2 if bd.page2 else P1)
        if bd.alt != prev.alt:
            acc.append(ALT_ON if bd.alt else ALT_OFF)
        assert len(acc) <= 5, (p.ident, bd.y, acc)
        if acc:
            lines[bd.y] = [(6 + 4 * i, sw) for i, sw in enumerate(acc)]
        prev = bd
    for y, acc in (extras or {}).items():
        lines[y] = sorted(lines.get(y, []) + acc)
    for y, acc in lines.items():
        k = p.kind(acc)
        p.lines[y] = k


def dhgr_bytes(c, bit7=0):
    """(aux even, main even, aux odd, main odd) of DHGR colour code c — the
    convention of the //e disk's A3 (patterns.py)."""
    bits = [((c >> ((i + 1) % 4)) & 1) for i in range(28)]
    out = []
    for seg in range(4):
        v = 0
        for j in range(7):
            v |= bits[seg * 7 + j] << j
        out.append(v | bit7)
    return out


def dfill(y0, y1, x0, x1, c, bit7=0, aux=PG_H1AUX, main=PG_H1):
    a0, m0, a1, m1 = dhgr_bytes(c, bit7)
    return FILL(aux, y0, y1, x0, x1, (a0, a1)) + FILL(main, y0, y1, x0, x1, (m0, m1))


def marks(bands):
    """The line marks of patterns.py, per band: numbers where the band is
    single-width HGR, ticks only (aux and main) in DHGR, none in text/lo-res
    bands (those get TMARKS by their picture)."""
    out = []
    ys = [b.y for b in bands] + [192]
    for i, bd in enumerate(bands):
        y0, y1 = ys[i], ys[i + 1]
        if bd.mode in ("HGR", "HGRM"):
            out += HMARKS(PG_H1, y0, y1, numbers=y1 - y0 >= 32)   # no number in a label strip
        elif bd.mode == "DHGR":
            out += HMARKS(PG_H1, y0, y1, numbers=False) + HMARKS(PG_H1AUX, y0, y1, numbers=False)
    return out


def head(bands):
    return E.header_strip((PG_H1,)) + marks(bands)


# ── the latch probe picture (spec § 1.1) ──────────────────────────────────────
LPP_HELP = ("L M SOLID=COL140, L M", "STRIPES=BW560")


def lpp(y0=40, y1=176, aux=PG_H1AUX, main=PG_H1):
    """Band L (bytes 1-13) code 6 with bit 7 SET, band M (14-26) code 6 bit 7
    clear, band R (27-38) bytes $21: two codes per byte in a 160 decode."""
    return (dfill(y0, y1, 1, 14, 6, 0x80, aux, main) + dfill(y0, y1, 14, 27, 6, 0, aux, main)
            + FILL(aux, y0, y1, 27, 39, (0x21, 0x21)) + FILL(main, y0, y1, 27, 39, (0x21, 0x21)))


def lpp_screen(p, latch, extras=None):
    bands = [Band(0, "HGRM"), Band(40, "DHGR"), Band(176, "HGRM")]
    plan(p, bands, latch, extras=extras, allow_edges=extras is not None)
    p.picture += head(bands) + lpp()
    p.picture += E.shared("pic_lpp_labels", HSTR(PG_H1, 1, 180, "L: BIT7=1")
                          + HSTR(PG_H1, 14, 180, "M: BIT7=0") + HSTR(PG_H1, 27, 180, "R: $21 160"))


# ════════════════════════════════════════════════════════════════════════════
#  M — Le Chat Mauve "Adaptateur IIc" on the DB-15 (RGB / Peritel)
# ════════════════════════════════════════════════════════════════════════════
def group_m():
    p = P('M', 1, "POWON", "LATCH AT POWER-ON", "NO AN3 EDGE YET",
          "POWER OFF 30 S, BOOT,", "PHOTO THIS FIRST", "PHOTO", xflags=X_POWERON)
    lpp_screen(p, None)
    p.spec = "A-01"
    p.settles = ("LeChatMauveCard.cpp armPowerOnLatch for the IIcAdapter: COL140 ([B] Feline manual, "
                 "[E] for the adapter) or 560 mono (the Video-7 patent's power-on)")
    p.outcomes = "L and M solid blue = COL140; thin stripes = 560 mono; L blue, M stripes = MIXED"
    seqs = [((0, 0), "OFF,OFF", "BW560"), ((1, 1), "ON,ON", "COL140"),
            ((0, 1), "OFF,ON", "MIXED"), ((1, 0), "ON,OFF", "160")]
    for i, (lt, name, mode) in enumerate(seqs):
        p = P('M', 2 + i, "S" + name.replace(",", "")[:4].replace("OFF", "0").replace("ON", "1"),
              f"80COL {name} > {mode}", "2 EDGES EACH VBL",
              "PATENT: " + mode, "L M R BANDS, PHOTO", "PHOTO")
        p.short = {"BW560": "S00", "COL140": "S11", "MIXED": "S01", "160": "S10"}[mode]
        lpp_screen(p, lt)
        p.spec = "A-02"
        p.settles = ("LeChatMauveCard.cpp clockFifo / dhgrModeFor: the two-edge sequence, data = 80COL, "
                     "clock = AN3 rising ([B] US 4,631,692; [D] AppleWin, MAME; [A] one //c unit)")
        p.outcomes = (f"POM2 predicts {mode}" + (" (folded to COL140 on the adapter)" if mode == "160" else "")
                      + "; another picture = a different latch rule")

    # A-08 LORES / DLORES
    p = P('M', 6, "LORES", "LORES AND DLORES BARS", "HEX 0-F, BOTH MODES",
          "16 LORES, 16 DLORES", "ORDER, SPLIT BLOCKS?", "PHOTO")
    bands = [Band(0, "HGR"), Band(52, "LORES"), Band(104, "HGRM"), Band(116, "DLORES"),
             Band(168, "HGRM")]
    plan(p, bands, (1, 1))
    p.picture += head(bands)
    p.picture += FILL(PG_T1, 6, 13, 0, 40, (0, 0)) + FILL(PG_T1, 14, 21, 0, 40, (0, 0))
    p.picture += FILL(PG_T1AUX, 14, 21, 0, 40, (0, 0))
    for c in range(16):
        b = c | (c << 4)
        ra = ((c >> 1) | ((c & 1) << 3)) & 15       # aux nibble: shown as rotl4 (Apple2Display.cpp)
        p.picture += FILL(PG_T1, 6, 13, 4 + 2 * c, 6 + 2 * c, (b, b))
        p.picture += FILL(PG_T1, 14, 21, 4 + 2 * c, 6 + 2 * c, (b, b))
        p.picture += FILL(PG_T1AUX, 14, 21, 4 + 2 * c, 6 + 2 * c, (ra | ra << 4, ra | ra << 4))
        p.picture += HSTR(PG_H1, 4 + 2 * c, 41, f"{c:X}") + HSTR(PG_H1, 4 + 2 * c, 105, f"{c:X}")
    p.picture += HSTR(PG_H1, 1, 170, "TOP LORES, BOTTOM DLORES (80COL)")
    p.picture += HSTR(PG_H1, 1, 181, "SAME COLOUR NUMBER IN BOTH ROWS")
    p.spec = "A-08"
    p.settles = ("Apple2Display_ChatMauve.cpp, the adapter's lo-res path: it has no data bus and must "
                 "decode the dot stream ([F], DEV § Le Chat Mauve)")
    p.outcomes = "Bars in palette order = POM2; a rotation or two colours in one block = a dot-stream decoder"

    # A-09 palette
    p = P('M', 7, "PALET", "PALETTE AND GREYS", "DHGR 16, GREYS, HGR 6",
          "GREY CARD IN THE PHOTO", "KNOBS AT CENTRE", "PHOTO")
    bands = [Band(0, "HGR"), Band(40, "HGRM"), Band(52, "DHGR"), Band(124, "HGRM"),
             Band(136, "DHGR"), Band(152, "HGRM"), Band(164, "HGR")]
    plan(p, bands, (1, 1))
    p.picture += head(bands)
    for c in range(16):
        p.picture += dfill(52, 108, 4 + 2 * c, 6 + 2 * c, c)
        p.picture += HSTR(PG_H1, 4 + 2 * c, 41, f"{c:X}")
    p.picture += dfill(108, 116, 4, 36, 15) + dfill(116, 124, 4, 36, 0)
    p.picture += HSTR(PG_H1, 4, 125, "5 (GREY)") + HSTR(PG_H1, 20, 125, "10 (GREY)")
    p.picture += dfill(136, 152, 4, 20, 5) + dfill(136, 152, 20, 36, 10)
    p.picture += HSTR(PG_H1, 4, 153, "BK0 GRN VIO ORG BLU WH0")
    for i, col in enumerate((E.BK0, E.GRN, E.VIO, E.ORG, E.BLU, E.WH0)):
        p.picture += FILL(PG_H1, 166, 192, 4 + 4 * i, 8 + 4 * i, col)
    p.spec = "A-09"
    p.settles = ("ChatMauvePalette.h: the Feline capture POM2 uses for the adapter ([D] AppleWin "
                 "PaletteRGB_Feline; the adapter's own levels [F])")
    p.outcomes = "A capture gives the adapter's palette; a photo gives the order and whether 5 and 10 differ"

    # A-11 MIXED variants
    mixed = [
        ("MXHGR", "HGR + MIXED, 40 COL", [Band(0, "HGR")], (1, 1), "HGR"),
        ("MXDH1", "DHGR + MIXED, COL140", [Band(0, "HGRM"), Band(40, "DHGR")], (1, 1), "DHGR"),
        ("MXDH0", "DHGR + MIXED, BW560", [Band(0, "HGRM"), Band(40, "DHGR")], (0, 0), "DHGR"),
        ("MXLR", "LORES + MIXED, 40 COL", [Band(0, "HGR"), Band(40, "LORES")], (1, 1), "LORES"),
        ("MXDLR", "DLORES + MIXED, 80 COL", [Band(0, "HGRM"), Band(40, "DLORES")], (1, 1), "DLORES"),
    ]
    for i, (short, title, bands, lt, kind) in enumerate(mixed):
        p = P('M', 8 + i, short, title, "TEXT ROWS 20-23", "TEXT CRISP OR", "DECODED AS GRAPHICS?",
              "PHOTO")
        for bd in bands:
            bd.alt = True                       # MouseText in the text band
        plan(p, bands, lt, mixed=True)
        p.picture += head(bands)
        if kind == "HGR":
            p.picture += E.bars5(PG_H1, 40, 160, "pic_bars_40_160")
        elif kind == "DHGR":
            for c in range(16):
                p.picture += dfill(40, 160, 4 + 2 * c, 6 + 2 * c, c)
        else:
            p.picture += FILL(PG_T1, 5, 20, 0, 40, (0, 0))
            if kind == "DLORES":
                p.picture += FILL(PG_T1AUX, 5, 20, 0, 40, (0, 0))
            for c in range(16):
                b = c | (c << 4)
                p.picture += FILL(PG_T1, 5, 20, 4 + 2 * c, 6 + 2 * c, (b, b))
                if kind == "DLORES":
                    ra = ((c >> 1) | ((c & 1) << 3)) & 15
                    p.picture += FILL(PG_T1AUX, 5, 20, 4 + 2 * c, 6 + 2 * c, (ra | ra << 4, ra | ra << 4))
        if kind in ("DHGR", "DLORES"):
            p.picture += E.TMARKS(PG_T80, 20, 24, 2)
            p.picture += TSTR(PG_T80, 8, 20, "80 COLUMNS: ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789")
            p.picture += TSTR(PG_T80, 8, 21, "INVERSE 80", inverse=True)
            p.picture += TSTR(PG_T80, 8, 22, "MOUSETEXT: ") + mousetext(PG_T80, 19, 22, 32)
            p.picture += TSTR(PG_T80, 8, 23, "!!!!!!!!!!..........::::::::::##########")
        else:
            p.picture += E.TMARKS(PG_T1, 20, 24, 0)
            p.picture += TSTR(PG_T1, 5, 20, "ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123")
            p.picture += TSTR(PG_T1, 5, 21, "INVERSE 0123456789", inverse=True)
            p.picture += TSTR(PG_T1, 5, 22, "MOUSE: ") + mousetext(PG_T1, 12, 22, 22)
            p.picture += TSTR(PG_T1, 5, 23, "!!!!!..........::::::::::")
        p.spec = "A-11"
        p.settles = ("The MIXED band through the adapter, 80-column text under DHGR included: POM2 paints it "
                     "as text whatever the latch (Table 11-17: TEXT differs from GR in DHGR mode)")
        p.outcomes = "Crisp text = POM2; coloured garbage in the band = decoded through the DHGR rule"

    # A-10 text, A-10b text with DHIRES on
    p = P('M', 13, "TEXT", "TEXT 40 AND 80 COLUMNS", "ALTCHAR ROWS 6-11",
          "ANY COLOUR IN TEXT?", "3 S VIDEO FOR FLASH", "PHOTO", text_header=True)
    bands = [Band(0, "TEXT40"), Band(48, "TEXT40", alt=True), Band(96, "TEXT80", alt=True)]
    plan(p, bands, (1, 1))
    p.picture += text40_body(3, 12) + text80_body(12, 24)
    p.spec = "A-10"
    p.settles = "LeChatMauveCard.cpp textMode for the adapter: white text, no colour text ([E] adapter)"
    p.outcomes = "White text = POM2; any colour = a text mode to model"

    p = P('M', 14, "TXTFB", "TEXT WITH DHIRES ON", "AUX $1F / $C4 (F/B)",
          "VIDEO-7 F/B SETUP:", "COLOURS OR WHITE?", "PHOTO", text_header=True)
    bands = [Band(0, "TEXT40D")]
    plan(p, bands, (1, 1))
    p.picture += text40_body(3, 24)
    p.picture += FILL(PG_T1AUX, 3, 13, 0, 40, (0x1F, 0x1F)) + FILL(PG_T1AUX, 13, 24, 0, 40, (0xC4, 0xC4))
    p.spec = "A-10b"
    p.settles = "Whether the adapter has a Video-7-style F/B text mode (POM2: no)"
    p.outcomes = "White text = POM2; colours by aux byte = F/B text exists on this adapter"

    # A-07 HGR edge and straddle cases
    p = P('M', 15, "HGRED", "HGR EDGES, BIT 7 PAIRS", "AN3 ON (HGR)",
          "BYTE PAIRS, EDGE DOTS", "LABELS ON THE RIGHT", "PHOTO")
    bands = [Band(0, "HGR")]
    plan(p, bands, (1, 1))
    p.picture += E.header_strip((PG_H1,)) + HMARKS(PG_H1, 0, 40)
    rows = []
    for n in (4, 5):                                   # even / odd first byte
        for b7a, b7b in ((0, 0x80), (0x80, 0)):
            rows.append((f"N={n} B7 {b7a >> 7}{b7b >> 7} CELL", [(n, 0x40 | b7a), (n + 1, 0x01 | b7b)]))
            rows.append((f"N={n} B7 {b7a >> 7}{b7b >> 7} RUN", [(n, 0x7F | b7a), (n + 1, 0x7F | b7b)]))
    for b7 in (0, 0x80):
        rows.append((f"X 0 1 278 279 B7 {b7 >> 7}", [(0, 0x03 | b7), (39, 0x60 | b7)]))
        rows.append((f"X 0 / 279 B7 {b7 >> 7}", [(0, 0x01 | b7), (39, 0x40 | b7)]))
        rows.append((f"RUNS AT EDGES B7 {b7 >> 7}", [(0, 0x7F | b7), (1, 0x7F | b7), (38, 0x7F | b7),
                                                    (39, 0x7F | b7)]))
    for i, (label, cells) in enumerate(rows):
        y = 44 + 10 * i
        for x, v in cells:
            p.picture += FILL(PG_H1, y, y + 7, x, x + 1, (v, v))
        p.picture += HSTR(PG_H1, 12, y, label)
    p.spec = "A-07"
    p.settles = ("Apple2Display_ChatMauve.cpp renderHiResChatMauve80: which byte's bit 7 colours a cell "
                 "across a byte boundary, and the first/last dots ([D] AppleWin only)")
    p.outcomes = "The colour of each pair's shared cell; whether dots 0, 1, 278, 279 show and in which colour"

    # A-06 mixed DHGR boundary
    p = P('M', 16, "MXBND", "MIXED MODE BOUNDARIES", "LATCH MIXED, 4 PHASES",
          "CUT OR REPEAT AT THE", "BIT-7 CHANGE?", "PHOTO")
    bands = [Band(0, "HGRM")]
    for r in range(8):
        bands.append(Band(50 + 18 * r, "DHGR"))
        bands.append(Band(58 + 18 * r, "HGRM"))
    plan(p, bands, (0, 1))
    p.picture += E.header_strip((PG_H1,)) + HMARKS(PG_H1, 0, 40)
    r = 0
    for phase in range(4):
        for left7, right7 in ((0x80, 0), (0, 0x80)):
            y = 50 + 18 * r
            k = 40 + phase                          # stream byte k: its first dot is 7k, 7k mod 4 = 3k mod 4
            a0, m0, a1, m1 = dhgr_bytes(6)
            for lo, hi, b7 in ((k - 16, k, left7), (k, k + 16, right7)):   # 16 stream bytes a side
                ac = [c for c in range(40) if lo <= 2 * c < hi]           # aux = even stream bytes
                mc = [c for c in range(40) if lo <= 2 * c + 1 < hi]       # main = odd
                p.picture += FILL(PG_H1AUX, y, y + 8, ac[0], ac[-1] + 1, (a0 | b7, a1 | b7))
                p.picture += FILL(PG_H1, y, y + 8, mc[0], mc[-1] + 1, (m0 | b7, m1 | b7))
            p.picture += HSTR(PG_H1, 1, y - 10, f"PHASE {phase}: BIT 7 {left7 >> 7} THEN {right7 >> 7} AT BYTE {k}")
            r += 1
    p.spec = "A-06"
    p.settles = ("Apple2Display.cpp mixed DHGR: a per-byte mux over a free 4-dot grid, cut and repeat "
                 "([A] one //c adapter, AppleWin PR #837); a second unit")
    p.outcomes = "The colour cells at each change of bit 7, by grid phase, against POM2's capture"

    # A-05 mid-frame latch change
    p = P('M', 17, "MIDFR", "LATCH CHANGE MID-FRAME", "LINES 64 AND 128, H40",
          "WHERE DOES THE PICTURE", "CHANGE (LINE, COLUMN)?", "PHOTO")
    ex = {64: [(40, AN3_HI), (44, AN3_LO)], 128: [(40, AN3_HI), (44, AN3_LO)]}
    lpp_screen(p, (0, 0), extras=ex)
    p.latch = (1, 1)
    p.spec = "A-05"
    p.settles = ("The latch replay (forEachBeamSegment, latchBefore) and the column an AN3 edge takes "
                 "effect at on the adapter (h - 24 in POM2, [F])")
    p.outcomes = "BW560 above line 64, MIXED to line 128, COL140 below; the column where each line changes"

    # A-13 40/80 alignment
    p = P('M', 18, "ALIGN", "40 AND 80 COLUMN EDGES", "ROWS 0-11 40, 12-23 80",
          "BARS AT THE LEFT EDGE", "LINE UP OR SHIFTED?", "PHOTO", text_header=True)
    bands = [Band(0, "TEXT40"), Band(96, "TEXT80")]
    plan(p, bands, (1, 1))
    p.picture += TSTR(PG_T1, 0, 3, "!") + TSTR(PG_T1, 39, 3, "!")
    p.picture += TSTR(PG_T1, 10, 3, "40 COLUMNS: ! AT COL 0")
    p.picture += COPY(PG_T1, 3, 4, 12)
    p.picture += TSTR(PG_T80, 0, 12, "!!") + TSTR(PG_T80, 78, 12, "!!")
    p.picture += TSTR(PG_T80, 20, 12, "80 COLUMNS: ! AT COLUMNS 0 1 78 79")
    p.picture += COPY(PG_T80, 12, 13, 24)
    p.spec = "A-13"
    p.settles = "Whether the 80-column picture sits 7 dots left of the 40-column one (POM2 = MAME: aligned)"
    p.outcomes = "Left bars of both halves in line = POM2; the 80-column bar half a character left = shift"

    # A-03 the reel
    p = P('M', 19, "REEL", "MODE SEQUENCE REEL", "", "SPACE: NEXT CASE",
          "TAB: AUTOMATIC FILM", "FILM", xflags=X_REEL, hook=4)
    bands = [Band(0, "HGRM"), Band(40, "DHGR"), Band(176, "HGRM")]
    p.o = -3
    p.latch = None
    p.vbl_first = p.kind([(6 + 4 * i, sw) for i, sw in
                          enumerate([GR, FULL, P1, HIRES, C40, AN3_LO, ALT_OFF, STORE_OFF])])
    p.lines[40] = p.kind([(6, C80)])
    p.lines[176] = p.kind([(6, C40)])
    p.picture += head(bands) + lpp()
    p.picture += E.CALL("pic_lpp_labels")
    p.spec = "A-03"
    p.settles = ("The adapter's inferred 80COL (plan P5): does a sequence's result depend on where it is "
                 "clocked and what the screen shows? POM2: never (the patent rule)")
    p.outcomes = "UP cases end COL140, DOWN cases BW560 in POM2; a case that differs = the quirk, with its condition"

    p = P('M', 20, "END", "ADAPTER SET TO COLOUR", "", "", "", "LOOK",
          xflags=X_SPECIAL, special=SPC_RESTORE)
    p.latch = (1, 1)
    p.spec = "A-99"
    p.settles = "Hazard: the adapter keeps its latch until power-off; the disk leaves it in COL140"
    p.outcomes = "Every text page of the disk does the same"


def mousetext(pg, col, row, n):
    """n MouseText glyphs ($40-$5F with ALTCHAR on), as raw screen bytes."""
    out = [0x05, pg, col, row, n] + [0x40 + (i % 32) for i in range(n)]
    return out


def text40_body(r0, r1):
    """Four kinds of 40-column row (normal, inverse, $40-$5F, punctuation),
    drawn once and copied down; the margin marks last."""
    out = []
    first = {}
    for i, row in enumerate(range(r0, r1)):
        kind = i % 4
        if kind in first:
            out += COPY(PG_T1, first[kind], row, row + 1, 4, 39)
            continue
        first[kind] = row
        if kind == 0:
            out += TSTR(PG_T1, 4, row, "NORMAL: ABCDEFGHIJKLMNOPQRSTUVWXYZ")
        elif kind == 1:
            out += TSTR(PG_T1, 4, row, "INVERSE 0123456789", inverse=True)
        elif kind == 2:
            out += RAMP(PG_T1, 4, row, 32, 0x40)        # flash, or MouseText under ALTCHAR
        else:
            out += TSTR(PG_T1, 4, row, "NORMAL: 0123456789 !\"#$%&'()*+,-./")
    return out + TMARKS(PG_T1, r0, r1, 0)


def text80_body(r0, r1):
    out = []
    first = {}
    for i, row in enumerate(range(r0, r1)):
        kind = i % 3
        if kind in first:
            out += COPY(PG_T80, first[kind], row, row + 1, 3, 39)
            continue
        first[kind] = row
        if kind == 0:
            out += TSTR(PG_T80, 6, row, "80 COLUMNS NORMAL ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789")
        elif kind == 1:
            out += TSTR(PG_T80, 6, row, "80 COLUMNS INVERSE 0123456789", inverse=True)
        else:
            out += [0x05, PG_T80, 6, row, 64] + [0x40 + (j % 32) for j in range(64)]
    return out + TMARKS(PG_T80, r0, r1, 2)


# ════════════════════════════════════════════════════════════════════════════
#  The reel (A-03): 12 conditions x 2 directions. Each case is a one-shot
#  sequence PRE runs once after the lock; the steady picture never clocks.
# ════════════════════════════════════════════════════════════════════════════
REEL_CONDITIONS = [
    ("VBL", "CLOCKED IN VBL L250"),
    ("DISPLAY", "CLOCKED IN DISPLAY"),
    ("B7CLR", "BIT 7 CLEAR ON SCREEN"),
    ("B7SET", "BIT 7 SET ON SCREEN"),
    ("TEXT", "TEXT ON AT CLOCK TIME"),
    ("MIXED", "MIXED ON, CLOCK L170"),
    ("LORES", "HIRES OFF AT CLOCK"),
    ("80COL4", "80COL 4 CYC BEFORE"),
    ("80COLF", "80COL ONE FRAME BEFORE"),
    ("POP", "C05E THEN C057 (POP)"),
    ("LINE", "EDGES ONE LINE APART"),
    ("FRAME", "EDGES ONE FRAME APART"),
]


for _c, _t in REEL_CONDITIONS:
    assert len(_t) <= 22, _t


def reel_case(cond, down):
    """[(f, L, h, sw)] for one case. down: COL140 -> BW560, else BW560 -> COL140."""
    s = C80 if down else C40             # start state: COL140 (down) or BW560 (up)
    t = C40 if down else C80             # target's 80COL
    acc = [(0, 194, 10, s), (0, 194, 14, AN3_HI), (0, 194, 18, AN3_LO), (0, 194, 22, AN3_HI),
           (0, 194, 26, AN3_LO)]
    if cond != "80COLF":
        acc.append((0, 196, 10, C80))     # DHGR on screen until the clock
    std = [(t, 26), (AN3_HI, 30), (AN3_LO, 34), (AN3_HI, 38), (AN3_LO, 42), (C80, 46)]

    def at(f, L, seq):
        return [(f, L, h, sw) for sw, h in seq]

    if cond == "VBL":
        acc += at(0, 250, std)
    elif cond == "DISPLAY":
        acc += at(0, 100, std)
    elif cond in ("B7CLR", "B7SET"):
        acc += [(0, 198, 10, P2)] + at(0, 100, std) + [(1, 194, 10, P1)]
    elif cond == "TEXT":
        acc += [(0, 96, 20, TXT)] + at(0, 100, std) + [(0, 104, 20, GR)]
    elif cond == "MIXED":
        acc += [(0, 198, 10, MIX)] + at(0, 170, std) + [(1, 194, 10, FULL)]
    elif cond == "LORES":
        acc += [(0, 96, 20, LORES)] + at(0, 100, std) + [(0, 104, 20, HIRES)]
    elif cond == "80COL4":
        acc += at(0, 100, [(t, 26), (AN3_HI, 30), (AN3_LO, 34), (t, 38), (AN3_HI, 42), (AN3_LO, 46),
                           (C80, 50)])
    elif cond == "80COLF":
        acc += [(0, 198, 10, t)] + at(1, 198, [(AN3_HI, 30), (AN3_LO, 34), (AN3_HI, 38), (AN3_LO, 42),
                                              (C80, 46)])
    elif cond == "POP":
        acc += at(0, 100, [(t, 20), (AN3_HI, 24), (AN3_LO, 28), (HIRES, 32), (AN3_HI, 36), (AN3_LO, 40),
                           (HIRES, 44), (C80, 48)])
    elif cond == "LINE":
        acc += at(0, 100, [(t, 26), (AN3_HI, 30), (AN3_LO, 34)]) + at(0, 101, [(AN3_HI, 30), (AN3_LO, 34),
                                                                            (C80, 38)])
    elif cond == "FRAME":
        acc += at(0, 100, [(t, 26), (AN3_HI, 30), (AN3_LO, 34)]) + at(1, 100, [(AN3_HI, 30), (AN3_LO, 34),
                                                                            (C80, 38)])
    return acc


def t_of(std, f, L, h):
    return f * FRAME[std] + ((L - 192) % LINES[std]) * 65 + h - 4


PREFIX = 16          # PRE's VBL disarm: 4 accesses, cycles 0-15 (machine_iic.s)


def timed_list(std, entries, start, store=False, o=None, jump=None):
    """entries [(f, L, h, op, addr, dst)] -> the 6502 list for one standard.
    op: 'R' read (LDA abs), 'W' write (STA abs); dst: result slot (STA abs
    after a read) or None. Returns (rows, T_end): rows are
    (T, opcode, addr, dst or 0xFF); T_end = where the final JMP starts."""
    rows = []
    cur = start
    for f, L, h, op, addr, dst in sorted(entries, key=lambda e: t_of(std, e[0], e[1], e[2])):
        T = t_of(std, f, L, h)
        pad = T - 3 - cur
        assert pad == 0 or pad >= 2, (std, L, h, pad)
        rows.append((T, 0xAD if op == 'R' else 0x8D, addr, 0xFF if dst is None else dst))
        cur = T + 1 + (4 if dst is not None else 0)
    if jump == "PROG":
        k = 0
        while True:
            T_end = 513 + o + k * FRAME[std]
            if T_end - cur == 0 or T_end - cur >= 2:
                break
            k += 1
    else:
        T_end = cur + 2
    return rows, T_end


def reel_entries(cond, down):
    out = []
    for f, L, h, sw in reel_case(cond, down):
        out.append((f, L, h, 'R' if sw >= 0x50 else 'W', 0xC000 | sw, None))
    return out


# ════════════════════════════════════════════════════════════════════════════
#  P — composite, PAL //c first (the //e disk's screens where they mean the
#  same thing on a //c, plus the //c's own)
# ════════════════════════════════════════════════════════════════════════════
def reuse(src, letter, number, spec, short=None, title=None):
    q = copy.deepcopy(src)
    p = Pat(letter, number, short or q.short, q.title, q.params, q.help1, q.help2, q.instr)
    p.__dict__.update({k: v for k, v in q.__dict__.items()
                       if k not in ("letter", "number", "short")})
    p.letter, p.number = letter, number
    p.short = short or q.short
    p.xflags, p.special = 0, 0
    p.latch = None
    p.spec = spec
    p.same_as = q.ident
    p.title = title or q.title                 # the //e's own title (<= 22 already)
    p.params = f"SAME AS //E {q.ident}"        # the photo says which //e screen it pairs with
    PATS.append(p)
    return p


def group_p(e):
    p = P('P', 1, "CARD", "COLOUR TEST CARD", "HGR, LORES, MIXED",
          "MONITOR MODEL AND", "INPUT IN THE E-MAIL", "PHOTO")
    bands = [Band(0, "HGR"), Band(128, "LORES")]
    plan(p, bands, (1, 1), mixed=True)
    p.picture += head(bands)
    for i, col in enumerate((E.BK0, E.GRN, E.VIO, E.ORG, E.BLU, E.WH0)):
        p.picture += FILL(PG_H1, 40, 80, 4 + 5 * i, 9 + 5 * i, col)
    for y in (80, 104, 127):
        p.picture += FILL(PG_H1, y, y + 1, 1, 39, E.WH0)
    for x in range(4, 37, 4):
        p.picture += FILL(PG_H1, 80, 128, x, x + 1, (0x03, 0x03))
    p.picture += FILL(PG_T1, 16, 20, 0, 40, (0, 0))
    for c in range(16):
        p.picture += FILL(PG_T1, 16, 20, 4 + 2 * c, 6 + 2 * c, (c | c << 4, c | c << 4))
    p.picture += E.TMARKS(PG_T1, 20, 24, 0)
    p.picture += TSTR(PG_T1, 5, 20, "MIXED TEXT: DOES IT SHOW COLOUR?")
    p.picture += TSTR(PG_T1, 5, 21, "ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123")
    p.picture += TSTR(PG_T1, 5, 22, "INVERSE TEXT", inverse=True)
    p.picture += TSTR(PG_T1, 5, 23, "#####$$$$$%%%%%&&&&&*****")
    p.spec = "B-01, B-08, C-04"
    p.settles = ("DEV § PAL colour encoder, the open owner decision: what each monitor kind shows from a "
                 "PAL //c's composite (NTSC-style 3.56 MHz chroma at PAL timing, [A] one photo)")
    p.outcomes = "Colour / monochrome / unstable colour, per monitor model and input"

    p = P('P', 2, "TXSEG", "TEXT INSIDE GRAPHICS", "LINES 40-79, H40-52",
          "A2M4023 OWNERS:", "PHOTO THROUGH IT", "PHOTO")
    p.picture += E.std_frame() + E.bars5(PG_H1, 40, 96, "pic_bars_40_96")
    p.picture += FILL(PG_T1, 5, 10, 0, 40, (0xA3, 0xA3))
    p.picture += FILL(PG_T1, 12, 20, 0, 40, (0, 0))
    for c in range(16):
        p.picture += FILL(PG_T1, 12, 20, 4 + 2 * c, 6 + 2 * c, (c | c << 4, c | c << 4))
    p.picture += E.TMARKS(PG_T1, 20, 24, 0)
    p.picture += TSTR(PG_T1, 5, 20, "COLOURED FRINGES ON THIS TEXT?")
    p.picture += TSTR(PG_T1, 5, 21, "ABCDEFGHIJKLMNOPQRSTUVWXYZ")
    p.set_lines(40, 80, [(40, TXT), (52, GR)])
    p.set_lines(96, 97, [(20, LORES)])
    p.vbl_first = p.kind(E.est(-3, mixed=MIX))
    p.spec = "B-02"
    p.settles = ("Whether the A2M4023 PAL adapter is the //e's PAL encoder (Sather Fig. 8.6: no chroma on "
                 "text) or a transcoder (DEV § PAL colour encoder, [E])")
    p.outcomes = "Text segment and MIXED text white = an encoder that clears on text; coloured = a transcoder"

    n = 3
    for src, spec in (("A8", "B-04, C-01"), ("A9", "B-04, C-01"), ("A1", "B-01"), ("A2", "B-01"),
                      ("A3", "B-01"), ("A5", "B-08")):
        reuse(e[src], 'P', n, spec)
        n += 1
    for h in range(11, 18):                  # B-03: //e C15-C21, TEXT off at 11..17
        reuse(e[f"C{h + 4}"], 'P', n, "B-03, C-02")
        n += 1
    reuse(e["C13"], 'P', n, "B-03, C-02")
    n += 1
    for src in ("C4", "C5", "C6", "C10", "C11", "C12"):
        reuse(e[src], 'P', n, "B-03 (partial bursts)")
        n += 1
    for src in ("B1", "B2", "B3", "B4", "B5", "B6", "B7", "B15", "B16", "B17"):
        reuse(e[src], 'P', n, "C-03 (burst loss)")
        n += 1


# ════════════════════════════════════════════════════════════════════════════
#  N — NTSC composite and monitor kinds
# ════════════════════════════════════════════════════════════════════════════
def group_n():
    p = P('N', 1, "KILL", "BURST-LESS BANDS", "1 2 4 8 16 32 LINES",
          "WHERE DOES THE COLOUR", "GO AND COME BACK?", "PHOTO")
    p.picture += E.std_frame() + E.bars5(PG_H1, 40, 192, "pic_bars_40_192")
    y = 40
    for nl in (1, 2, 4, 8, 16, 32):
        p.set_lines(y, y + nl, E.KILL)
        p.picture += HSTR(PG_H1, 36, y, f"{nl}")
        y += nl + 16
    p.vbl_first = p.kind(E.est(-3))
    p.spec = "C-03"
    p.settles = ("BurstMonitor.h, the NTSC colour killer ([D] GSSquared's AppleColor model): lines "
                 "without burst before the colour goes, lines with it before it returns, per monitor")
    p.outcomes = "Per band: colour kept / lost from line x to y; write the monitor model"

    p = P('N', 2, "KILL2", "BURST-LESS 64 AND 100", "LINES 0-63, 92-191",
          "WHERE DOES THE COLOUR", "GO AND COME BACK?", "PHOTO")
    p.picture += E.std_frame() + E.bars5(PG_H1, 40, 192, "pic_bars_40_192")
    p.set_lines(0, 64, E.KILL)
    p.set_lines(92, 192, E.KILL)
    p.vbl_first = p.kind(E.est(-3))
    p.spec = "C-03"
    p.settles = "The killer's long-run behaviour (GSSquared: ~131 burst-less lines after a long lock)"
    p.outcomes = "First grey line in each band, first coloured line after it"

    p = P('N', 3, "MONO", "MONOCHROME REFERENCE", "TEXT, WHITE FIELD",
          "PHOSPHOR COLOUR AND", "SHARPNESS", "PHOTO", text_header=True)
    bands = [Band(0, "TEXT40")]
    plan(p, bands, (1, 1))
    p.picture += text40_body(3, 16)
    p.picture += FILL(PG_T1, 16, 24, 4, 36, (0x20, 0x20))
    p.spec = "C-04"
    p.settles = "Apple2Display.cpp mono tints (white / green / amber [E]): the //c monitor's phosphor"
    p.outcomes = "Phosphor colour on a white field, text sharpness"


# ════════════════════════════════════════════════════════════════════════════
#  G — timing and machine: mid-line switches on the //c
# ════════════════════════════════════════════════════════════════════════════
def staircase(p, start, seam_sw, y0, nb, height, label=True):
    for b in range(nb):
        y = y0 + height * b
        p.set_lines(y, y + height, start + [(30 + b, seam_sw)])


def group_g(e):
    n = 1
    for i in range(1, 13):
        reuse(e[f"D{i}"], 'G', n, "G-01 (as on the //e)")
        n += 1
    o = -5
    # G13 MIXED: rows 20-23 only, 2-line bands
    p = P('G', n, "MIXED", "MIXED OFF > ON", "LINES 160-191, H30-45",
          "CLOSE-UP: WHICH BYTE", "AT SEAM, 2-LINE STEPS", "PHOTO", origin=o)
    p.picture += E.std_frame()
    p.picture += FILL(PG_H1, 40, 192, 4, 35, (0x00, 0x7F))
    p.picture += FILL(PG_T1, 20, 24, 4, 35, (0x00, 0xAA)) + FILL(PG_T1, 20, 24, 39, 40, (0xAD, 0xAD))
    staircase(p, [(20, FULL)], MIX, 160, 16, 2)
    p.vbl_first = p.kind(E.est(o))
    n += 1
    # G14 80STORE with PAGE2 on
    p = P('G', n, "STORE", "80STORE OFF > ON", "PAGE2 ON, SEAM H30-48",
          "CLOSE-UP: PAGE 2 LEFT", "PAGE 1 RIGHT OF SEAM", "PHOTO", origin=o, hgr2_header=True)
    p.picture += E.std_frame((PG_H1, PG_H2), split=False)
    p.picture += FILL(PG_H1, 40, 192, 4, 35, (0x00, 0x7F)) + FILL(PG_H2, 40, 192, 4, 35, (0xFF, 0x80))
    staircase(p, [(16, P2), (20, STORE_OFF)], STORE_ON, 40, 19, 8)
    for b in range(0, 19, 2):
        p.picture += HSTR(PG_H1, 36, 40 + 8 * b, f"{30 + b}") + HSTR(PG_H2, 36, 40 + 8 * b, f"{30 + b}")
    p.vbl_first = p.kind(E.est(o))
    n += 1
    # G15 DHIRES on with 80COL off (HGR)
    p = P('G', n, "AN3HR", "AN3 OFF, 80COL OFF", "HGR, SEAM H30-48",
          "CLOSE-UP: HALF-DOT", "SHIFT RIGHT OF SEAM?", "PHOTO", origin=o)
    p.picture += E.std_frame()
    p.picture += FILL(PG_H1, 40, 192, 4, 35, (0x80, 0xFF))
    staircase(p, [(20, AN3_HI)], AN3_LO, 40, 19, 8)
    for b in range(0, 19, 2):
        p.picture += HSTR(PG_H1, 36, 40 + 8 * b, f"{30 + b}")
    p.vbl_first = p.kind(E.est(o))
    n += 1
    # G16 ALTCHAR
    p = P('G', n, "ALTCH", "ALTCHAR OFF > ON", "TEXT, SEAM H30-48",
          "CLOSE-UP: FLASH LEFT,", "MOUSETEXT RIGHT", "PHOTO", origin=o)
    p.picture += E.std_frame(split=True)
    p.picture += RAMP(PG_T1, 4, 5, 31, 0x40) + COPY(PG_T1, 5, 6, 24, 4, 35)
    p.picture += TMARKS(PG_T1, 5, 24, 0)
    staircase(p, [(18, TXT), (22, ALT_OFF)], ALT_ON, 40, 19, 8)
    p.vbl_first = p.kind(E.est(o))
    n += 1
    for q in PATS[-4:]:
        q.spec = "G-01" if q.short != "ALTCH" else "G-02"
        q.settles = ("Apple2Display_Beam.cpp beamColForEvent on the //c: the //c's TMG/GLU 'assumed to "
                     "shift the same way' as the //e ([F]); ALTCHAR's column (h - 25, [A] on the //e) [F] on the //c")
        q.outcomes = "The seam moves one byte per band; its column for each band against POM2's capture"
    # G17 7M LORES
    p = P('G', n, "LR7M", "LORES WITH DHIRES ON", "LOWER BARS: DHIRES ON",
          "SOLID OR FRAGMENTS", "IN THE LOWER BARS?", "PHOTO")
    bands = [Band(0, "HGR"), Band(52, "LORES"), Band(104, "HGRM"), Band(116, "LORES7M"),
             Band(168, "HGRM")]
    plan(p, bands, (1, 1))
    p.picture += head(bands)
    p.picture += FILL(PG_T1, 6, 13, 0, 40, (0, 0)) + FILL(PG_T1, 14, 21, 0, 40, (0, 0))
    for c in range(16):
        b = c | (c << 4)
        p.picture += FILL(PG_T1, 6, 13, 4 + 2 * c, 6 + 2 * c, (b, b))
        p.picture += FILL(PG_T1, 14, 21, 4 + 2 * c, 6 + 2 * c, (b, b))
        p.picture += HSTR(PG_H1, 4 + 2 * c, 41, f"{c:X}") + HSTR(PG_H1, 4 + 2 * c, 105, f"{c:X}")
    p.picture += HSTR(PG_H1, 1, 170, "TOP: LORES. BOTTOM: DHIRES ON")
    p.picture += HSTR(PG_H1, 1, 181, "0 5 A F SOLID ON A //E")
    p.spec = "G-03, A-12"
    p.settles = ("Apple2Display_LoRes7M.cpp sevenMLores for the //c (TMG 'assumed to keep its VID7M "
                 "equations', [F]); on RGB, the adapter's path for it")
    p.outcomes = "Fragments like the //e = keep sevenMLores for //c; plain lo-res = drop it"
    n += 1
    # G18 / G19 character sets
    for alt in (False, True):
        p = P('G', n, "CHAR" + ("A" if alt else "N"), "CHARSET, ALTCHAR " + ("ON" if alt else "OFF"),
              "ROWS 20-23: AN2 ON", "ONE PHOTO PER POSITION", "OF THE KEYBOARD SWITCH", "PHOTO",
              text_header=True)
        bands = [Band(0, "TEXT40", alt=alt)]
        plan(p, bands, (1, 1), extras={160: [(14, AN2_ON)]})
        p.picture += TSTR(PG_T1, 4, 3, "0 1 2 3 4 5 6 7 8 9 A B C D E F")
        for r in range(16):
            p.picture += TSTR(PG_T1, 1, 4 + r, f"{r:X}")
            p.picture += RAMP(PG_T1, 4, 4 + r, 16, r << 4, 1, 2)
        for r in range(4):
            p.picture += RAMP(PG_T1, 4, 20 + r, 32, (r << 6) + 1)
        p.spec = "G-13"
        p.settles = ("Which character ROM a localised //c carries; whether $C05D (AN2 on a //e) does "
                     "anything on a //c (POM2 switches the //e's alternate set, Memory.cpp)")
        p.outcomes = "The glyphs of each code; rows 20-23 identical to the grid = AN2 ignored"
        n += 1
    # the AN2 access is a read of $C05D at line 160; its VBL undo:
    for q in PATS[-2:]:
        kv = q.kinds[q.vbl_last].acc + [(q.o + 9 + 4 * len(q.kinds[q.vbl_last].acc), AN2_OFF)]
        q.vbl_last = q.kind(kv)


# ════════════════════════════════════════════════════════════════════════════
#  F — the free bench, R — results and the opt-ins
# ════════════════════════════════════════════════════════════════════════════
def group_f():
    p = P('F', 1, "BENCH", "FREE BENCH", "", "UP/DOWN: FIELD",
          "+ - BY 1, < > BY 8", "LOOK", origin=0, bench=True, hgr2_header=True)
    p.picture += E.std_frame((PG_H1, PG_H2))
    p.picture += E.bars5(PG_H1, 40, 192, "pic_bars_40_192")
    for i, col in enumerate((E.BLU, E.ORG, E.VIO, E.GRN, E.BK0)):
        p.picture += FILL(PG_H2, 40, 192, 5 + 6 * i, 11 + 6 * i, col)
    p.picture += FILL(PG_T1, 5, 24, 4, 38, (0x20, 0xAA))
    p.picture += TMARKS(PG_T1, 5, 24, 0)
    p.picture += FILL(PG_H1AUX, 40, 192, 4, 38, (0x2A, 0x55))
    p.picture += FILL(PG_T1AUX, 5, 24, 4, 38, (0xAA, 0x20))
    p.kind([(0, TXT), (0, GR)])     # placeholder, rewritten at run time
    p.vbl_first = p.kind([(3 + 4 * i, sw) for i, sw in
                          enumerate([GR, FULL, P1, HIRES, AN3_HI, C40, ALT_OFF, STORE_OFF])],
                         relative=True)
    p.spec = "any"
    p.settles = "Anything a beam racer wants to see on the iron: every //c video switch, any hpos, any lines"
    p.outcomes = "Note the six values in the header with the photo"


def group_r():
    p = P('R', 1, "RESLT", "AUTOMATIC RESULTS", "", "", "", "PHOTO", xflags=X_SPECIAL,
          special=SPC_RESULTS)
    p.spec = "G-04 to G-08, G-12, G-14, D-01, D-02"
    p.settles = "See § Results: every line read or measured by the disk without a question"
    p.outcomes = "One photo of the page; the check digits catch a misread line"
    p = P('R', 2, "SERTX", "SERIAL CLOCK (OPT-IN)", "", "", "", "PHOTO", xflags=X_SPECIAL,
          special=SPC_SERIAL)
    p.spec = "G-10, G-11"
    p.settles = "SuperSerialCard.cpp's ACIA clock on a //c's built-in port (1.8432 MHz, or 14M/8 on early boards)"
    p.outcomes = "Cycles for 4000 bytes at 19200 baud: see § Results for the expected values"
    p = P('R', 3, "CLOCK", "ONE-HOUR FRAME COUNTER", "", "", "", "PHOTO", xflags=X_SPECIAL,
          special=SPC_COUNTER)
    p.spec = "B-07(b)"
    p.settles = "CpuClock.h's //c PAL clock (1 015 625 Hz, [F] for the //c PAL)"
    p.outcomes = "Two photos an hour apart: frames per second of real time"


# ── the timed probe list the results page runs (machine_iic.s) ───────────────
FB_SPOTS = [(0, 26), (1, 40), (63, 55), (100, 33), (190, 50), (191, 56)]
LOW7_REGS = [0xC019, 0xC041, 0xC060, 0xC061, 0xC062, 0xC063, 0xC064, 0xC065, 0xC066, 0xC067, 0xC07E]
SER_FLOAT = [0xC090, 0xC097, 0xC0A0, 0xC0A7]


def fb_byte(L, c):
    """The byte results_iic fills HGR page 1 with at line L, byte c."""
    return (((L & 7) << 5) | (c & 31)) & 0xFF


def verify_entries():
    """The boot's frame proof and Technical Note #9's latch rules, read right
    after the lock (machine_iic.s verify_done): (f, L, h, op, addr, dst) and
    the bit 7 each read must give in POM2."""
    e = [(0, 100, 30, 'R', 0xC070, None),      # clear VBLINT mid-frame
         (0, 191, 63, 'R', 0xC019, 0),         # E+F-1: before the edge -> 0
         (1, 100, 30, 'R', 0xC070, None),
         (1, 191, 64, 'R', 0xC019, 1),         # E+2F: on the edge -> 1 (frame = F exactly)
         (2, 192, 30, 'R', 0xC019, 2),         # read again: the latch holds -> 1
         (2, 194, 30, 'R', 0xC07E, None),      # a read of $C07E acknowledges
         (2, 196, 30, 'R', 0xC019, 3),         # -> 0
         (3, 192, 30, 'R', 0xC019, 4),         # the next edge -> 1
         (3, 194, 30, 'R', 0xC070, None),      # $C070 acknowledges
         (3, 196, 30, 'R', 0xC019, 5)]         # -> 0
    return e, [0, 1, 1, 0, 1, 0]


def probe_entries():
    """(f, L, h, op, addr, dst) and the expected floating-bus byte of each read."""
    ents, exp = [], []
    dst = 0
    for L, h in FB_SPOTS:
        ents.append((0, L, h, 'R', 0xC050, dst)); exp.append(fb_byte(L, h - 25)); dst += 1
    # LOW7: two passes, lines 12-15 and 116-119 (other line&7, other columns)
    for pas, (L0, h0) in enumerate(((12, 26), (117, 27))):
        L, h = L0, h0
        for reg in LOW7_REGS + SER_FLOAT:
            ents.append((0, L, h, 'R', reg, dst)); exp.append(fb_byte(L, h - 25)); dst += 1
            h += 8
            if h > 62:
                L, h = L + 1, h0
    return ents, exp


def validate(p):
    for ki, k in enumerate(p.kinds):
        if p.bench and ki == 0:
            continue
        offs = sorted(c if k.relative else c - p.o - 6 for c, sw in k.acc)
        for b in offs:
            assert 3 <= b <= 52 and b != 51, (p.ident, ki, k.acc, b)
        for a, b in zip(offs, offs[1:]):
            assert b - a >= 4, (p.ident, k.acc)
    assert len(p.kinds) <= 32, p.ident
    if not (p.xflags & X_SPECIAL):
        assert p.vbl_first is not None, p.ident
    assert len(p.short) <= 5, p.short
    for s in (p.title, p.params, p.help1, p.help2):
        assert len(s) <= 22, (p.ident, s)


def build():
    PATS.clear()
    E.build()
    e = {p.ident: p for p in E.PATTERNS}
    group_m(); group_p(e); group_n(); group_g(e); group_f(); group_r()
    for p in PATS:
        validate(p)
    return PATS


# ── output ─────────────────────────────────────────────────────────────────
STRPOOL = {}


def pool(text):
    if text not in STRPOOL:
        STRPOOL[text] = f"sq_{len(STRPOOL)}"
    return STRPOOL[text]


GROUP_HEAD = {'M': "M:RGB", 'P': "P:COMPOS", 'N': "N:NTSC", 'G': "G:TIMING", 'F': "F:BENCH",
              'R': "R:RESULT"}


def refs(cmds):
    return [v[1] for v in cmds if isinstance(v, tuple)]


def write_inc(path):
    pats = build()
    STRPOOL.clear()
    L = ["; GENERATED by tools/calibration/patterns_iic.py — do not edit.", "",
         '        .segment "LCDATA"']
    A = ['        .segment "AUXPIC"']        # each screen's picture: aux memory, copied to POOL to draw
    M = ['        .segment "MAINDATA"']      # strings and the reel: main memory
    L.append(f"PATTERN_COUNT = {len(pats)}")
    L.append(f"REEL_COUNT = {2 * len(REEL_CONDITIONS)}")
    L.append(f"X_SPECIAL = {X_SPECIAL}")
    L.append(f"X_REEL = {X_REEL}")
    L.append(f"X_POWERON = {X_POWERON}")
    letters = []
    for p in pats:
        if p.letter not in letters:
            letters.append(p.letter)
    L.append(f"GROUP_N = {len(letters)}")
    L.append("group_letters:")
    E.emit_bytes(L, [ord(c) for c in letters] + [0])
    starts = [next(i for i, p in enumerate(pats) if p.letter == c) for c in letters]
    counts = [sum(1 for p in pats if p.letter == c) for c in letters]
    L.append("group_start:")
    E.emit_bytes(L, starts)
    L.append("group_count:")
    E.emit_bytes(L, counts)
    # contents layout: 4 columns of 22 rows, a heading before each group
    slot = 0
    cx, cy, hx, hy, hs = [], [], [], [], []
    for gi, c in enumerate(letters):
        hx.append(10 * (slot // 22)); hy.append(2 + slot % 22); hs.append(pool(GROUP_HEAD[c]))
        slot += 1
        for p in pats[starts[gi]:starts[gi] + counts[gi]]:
            cx.append(10 * (slot // 22)); cy.append(2 + slot % 22)
            slot += 1
    assert slot <= 88, slot
    L.append("cont_x:")
    E.emit_bytes(L, cx)
    L.append("cont_y:")
    E.emit_bytes(L, cy)
    L.append("head_x:")
    E.emit_bytes(L, hx)
    L.append("head_y:")
    E.emit_bytes(L, hy)
    L.append("head_s:")
    L.append("        .addr " + ", ".join(hs))
    L.append("pattab_lo:")
    L.append("        .byte " + ",".join(f"<pat_{p.ident}" for p in pats))
    L.append("pattab_hi:")
    L.append("        .byte " + ",".join(f">pat_{p.ident}" for p in pats))
    used = set()
    for p in pats:
        flags = (1 if p.aux else 0) | (2 if p.hgr2_header else 0) | (4 if p.text_header else 0) \
            | (8 if p.bench else 0) | (INSTR[p.instr] << 4)
        L.append(f"pat_{p.ident}:")
        vf = 0 if p.vbl_first is None else p.vbl_first
        E.emit_bytes(L, [ord(p.letter), p.number, flags, p.o & 0xFF, p.hook, p.hook_k, p.hook_op,
                         vf, 0xFF if p.vbl_last is None else p.vbl_last, len(p.kinds)])
        L.append(f"        .addr pic_{p.ident}, str_{p.ident}, kinds_{p.ident}, runs_{p.ident}")
        E.emit_bytes(L, [p.xflags, p.special, LATCH[p.latch]])
        plen = len(p.picture) + 1
        assert plen <= 2048, (p.ident, plen)        # the POOL buffer
        E.emit_bytes(L, [plen & 0xFF, plen >> 8])
        entry = f"{p.ident:<3} {p.short:<5}"
        assert len(entry) == 9, entry
        L.append(f"str_{p.ident}:")
        L.append("        .addr " + ", ".join(pool(x) for x in (p.title, p.params, p.help1, p.help2, entry)))
        L.append(f"kinds_{p.ident}:")
        for k in p.kinds:
            data = [len(k.acc) | (0x80 if k.relative else 0)]
            for c, sw in k.acc:
                data += [c & 0xFF, sw]
            E.emit_bytes(L, data)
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
        E.emit_bytes(L, runs)
        A.append(f"pic_{p.ident}:")
        E.emit_bytes(A, p.picture + [0x00])
        used.update(refs(p.picture))
    # shared pictures actually referenced (transitively)
    todo = list(used)
    while todo:
        lab = todo.pop()
        for r in refs(E.SHARED[lab]):
            if r not in used:
                used.add(r)
                todo.append(r)
    for label, cmds in E.SHARED.items():
        if label in used:
            L.append(f"{label}:")
            E.emit_bytes(L, cmds)
    # the reel: 24 cases
    reel = next(p for p in pats if p.xflags & X_REEL)
    cases = []
    for down in (False, True):
        for cond, title in REEL_CONDITIONS:
            cases.append((cond, title, down))
    M.append("reel_lo:")
    M.append("        .byte " + ",".join(f"<reel_{i}" for i in range(len(cases))))
    M.append("reel_hi:")
    M.append("        .byte " + ",".join(f">reel_{i}" for i in range(len(cases))))
    for i, (cond, title, down) in enumerate(cases):
        for std in (0, 1):                               # validated for both standards
            timed_list(std, reel_entries(cond, down), PREFIX, o=reel.o, jump="PROG")
        acc = reel_case(cond, down)
        M.append(f"reel_{i}:")
        page2 = 1 if cond == "B7CLR" else 2 if cond == "B7SET" else 0
        E.emit_bytes(M, [page2, 0 if down else 3])
        M.append("        .addr " + ", ".join((pool(title), pool("COL140 > BW560" if down else "BW560 > COL140"))))
        acc = sorted(acc, key=lambda e: t_of(0, e[0], e[1], e[2]))
        assert acc == sorted(acc, key=lambda e: t_of(1, e[0], e[1], e[2]))
        M.append(f"        .byte {len(acc)}")
        for f, Ln, h, sw in acc:                         # f | L.8 << 1, L, h, switch
            E.emit_bytes(M, [f | ((Ln >> 8) << 1), Ln & 0xFF, h, sw])
    # page 2 for the reel's bit-7 cases: DHGR code 6 everywhere, bit 7 clear / set
    for lab, b7 in (("pic_p2_b7clr", 0), ("pic_p2_b7set", 0x80)):
        L.append(f"{lab}:")
        E.emit_bytes(L, dfill(0, 192, 0, 40, 6, b7, aux=PG_H2AUX, main=PG_H2) + [0x00])
    # the boot's verify reads
    ents, vexp = verify_entries()
    L.append("verify_exp:")
    E.emit_bytes(L, vexp)
    for std in (0, 1):
        rows, tend = timed_list(std, ents, 0)
        L.append(f"verify_{std}:")
        L.append(f"        .byte {len(rows)}")
        for T, opc, addr, dst in rows:
            E.emit_bytes(L, [T & 0xFF, T >> 8, opc, addr & 0xFF, addr >> 8, dst])
        E.emit_bytes(L, [tend & 0xFF, tend >> 8])
    # the results page's timed probes
    ents, exp = probe_entries()
    L.append(f"PROBE_N = {len(ents)}")
    L.append("probe_exp:")
    E.emit_bytes(L, exp)
    for std in (0, 1):
        rows, tend = timed_list(std, ents, 0)
        L.append(f"probe_{std}:")
        L.append(f"        .byte {len(rows)}")
        for T, opc, addr, dst in rows:
            E.emit_bytes(L, [T & 0xFF, T >> 8, opc, addr & 0xFF, addr >> 8, dst])
        E.emit_bytes(L, [tend & 0xFF, tend >> 8])
    for text, label in STRPOOL.items():
        M.append(f"{label}:")
        E.emit_bytes(M, [len(text)] + list(text.encode("ascii")))
    L.append("font35:")
    data = []
    for c in range(0x20, 0x60):
        rows = E.FONT.get(chr(c), "000 000 000 000 000").split()
        data += [int(r, 2) for r in rows]
    E.emit_bytes(L, data, per=15)
    with open(path, "w") as f:
        f.write("\n".join(L + A + M) + "\n")


# ── documentation table ───────────────────────────────────────────────────
def acc_text(acc, o=None):
    return ", ".join(f"{E.hp(c)} {SWNAME[sw]}" for c, sw in acc)


def write_doc(path):
    pats = build()
    out = ["| ID | Spec | Do | Title | Latch | Switch accesses (line: hpos switch) |",
           "|---|---|---|---|---|---|"]
    lname = {None: "-", (0, 0): "BW560", (0, 1): "MIXED", (1, 0): "160", (1, 1): "COL140"}
    for p in pats:
        sa = f" (= //e {p.same_as})" if p.same_as else ""
        if p.xflags & X_SPECIAL:
            out.append(f"| {p.ident} | {p.spec} | {p.instr.lower()} | {p.title} | "
                       f"{lname[p.latch] if p.latch else '-'} | text screen (§ {p.title.title()}) |")
            continue
        if p.bench:
            out.append(f"| {p.ident} | {p.spec} | look | {p.title} | - | live (see § F1) |")
            continue
        segs = []
        y = 0
        while y < LINES_VIS:
            k = p.lines[y]
            n = 1
            while y + n < LINES_VIS and p.lines[y + n] == k:
                n += 1
            if k is not None:
                a = acc_text(p.kinds[k].acc)
                segs.append(f"{y}-{y + n - 1}: {a}" if n > 1 else f"{y}: {a}")
            y += n
        if len(segs) > 8:
            segs = segs[:3] + [f"… ({len(segs) - 6} more runs) …"] + segs[-3:]
        segs.append("192: " + acc_text(p.kinds[p.vbl_first].acc))
        if p.vbl_last is not None:
            segs.append("last VBL line: " + acc_text(p.kinds[p.vbl_last].acc))
        if p.xflags & X_REEL:
            segs = ["24 one-shot cases (§ The reel)"] + segs
        out.append(f"| {p.ident}{sa} | {p.spec} | {p.instr.lower()} | {p.title} | {lname[p.latch]} | "
                   f"{'; '.join(segs)} |")
    out.append("")
    out.append("Reel cases (T = cycles after line 192 hpos 4, PAL / NTSC; accesses as line:hpos switch):")
    out.append("")
    out.append("| Case | Condition | Direction | One-shot accesses (frame f, line, hpos) |")
    out.append("|---|---|---|---|")
    i = 0
    for down in (False, True):
        for cond, title in REEL_CONDITIONS:
            i += 1
            acc = "; ".join(f"f{f} {L}:{h} {SHORTSW[sw]}" for f, L, h, sw in reel_case(cond, down))
            out.append(f"| {i} | {title} | {'COL140 > BW560' if down else 'BW560 > COL140'} | {acc} |")
    with open(path, "w") as f:
        f.write("\n".join(out) + "\n")


if __name__ == "__main__":
    outdir = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(outdir, exist_ok=True)
    write_inc(os.path.join(outdir, "patterns_iic.inc"))
    write_doc(os.path.join(outdir, "patterns_iic.md"))
    print(f"{len(PATS)} patterns -> {outdir}")
