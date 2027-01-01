; POM2 Apple II Emulator — calibration disk: engine definitions (engine.inc)
; Copyright (C) 2026 VERHILLE Arnaud
; SPDX-License-Identifier: GPL-3.0-or-later
;
; A bootable 5.25" disk for a REAL Apple //e on a composite monitor, PAL or
; NTSC: numbered test screens, each held steady by a beam kernel that is
; exact to the cycle, to photograph and compare with POM2's picture.
; Original code, no Apple code; booted by POM2's own loader (pom2_disk boot,
; src/DiskBuilder.h), loaded at $6000. It never writes to the disk.
;
; ── The beam kernel ─────────────────────────────────────────────────────────
; Every scanline of the frame (312 PAL / 262 NTSC, measured on $C019 at boot)
; runs one 65-cycle routine through a JSR: JSR (6) + body (53) + RTS (6). The
; frame program is the list of those JSRs, from line 200 round to line 199,
; then a JMP back (line 199's routine has a 50-cycle body to pay for it). The
; routine for line L starts its JSR at hpos `o` of line L (o is signed, chosen
; per pattern; a negative o starts it on line L-1), so an access at body cycle
; b lands on hpos o+6+b. The routines are COMPILED at run time from the
; pattern's (cycle, switch) pairs (patterns.inc, made by patterns.py).
;
; Cycle counts are the same on an NMOS 6502 and a 65C02: the kernel uses only
; LDA/STA abs, LDA (zp),Y with no page crossing, STA abs,X (its dummy read is a
; keyboard read of $C00x, which changes nothing), NOP, BIT zp, LDX #, DEX,
; BNE/BPL/BMI that never cross a page, JSR, RTS, JMP abs, INC/DEC/LDA/STA zp,
; STA (zp),Y, ADC/CMP immediate or zp with D clear. No abs,X read-modify-write,
; no decimal mode, no JMP (ind).
;
; Beam position convention: POM2's hpos 0-64 of the 65-cycle line, counted at
; the cycle of the bus access (the 4th cycle of LDA abs). HBL hpos 0-24, colour
; burst hpos 13-16, the first visible byte fetched at hpos 25. A read of $C019
; at hpos 64 of line 191 is the first one to see VBL (POM2's [A]-anchored edge,
; docs/dev/display-beam-racing.md § Beam racing: replaying mid-frame soft switches and RAM writes).

        .setcpu "6502"


; ── memory map ──────────────────────────────────────────────────────────────
.ifndef IIC
POOL    = $0C00         ; compiled line routines
PROG    = $1800         ; the frame program (<= 313 JSRs + a JMP)
SYNC1   = $1D00         ; generated: coarse $C019 wait
SYNC2   = $1E00         ; generated: the converging loop
PRE     = $1F00         ; generated: verify (boot) / preroll (each pattern)
.else
; the //c: PRE also runs the reel's one-shot sequences (up to 3 frames of
; padding) and the results page's timed probes, so it gets 1.5 KB
POOL    = $0C00         ; compiled line routines (also the CRC-32 table at boot)
PROG    = $1400
SYNC1   = $1800         ; generated: arm VBLINT, coarse wait
SYNC2   = $1900         ; generated: the converging loop
PRE     = $1A00         ; generated: disarm + preroll / one-shot / probes
.endif

KBD     = $C000
KBDSTRB = $C010
RDVBL   = $C019

; descriptor offsets (patterns.py write_inc)
D_LETTER = 0
D_NUM   = 1
D_FLAGS = 2
D_O     = 3
D_HOOK  = 4
D_HK    = 5
D_HOP   = 6
D_VF    = 7
D_VL    = 8
D_NK    = 9
D_PIC   = 10
D_STR   = 12
D_KINDS = 14
D_RUNS  = 16
D_XFLAGS = 18           ; //c build only (patterns_iic.py): special, reel, power-on
D_SPECIAL = 19
D_LATCH = 20
D_PICLEN = 21           ; //c: the picture's length (it is copied from aux memory)

; ── zero page ───────────────────────────────────────────────────────────────
p0      = $00
p1      = $02
p2      = $04
t0      = $06
t1      = $07
t2      = $08
t3      = $09
t4      = $0A
t5      = $0B
t6      = $0C
t7      = $0D
; the status block — fixed addresses, read by tests/calibration_disk_test.cpp
st_cur  = $10           ; pattern index
st_run  = $11           ; 1 while the kernel runs
st_std  = $12           ; 0 PAL, 1 NTSC
st_o    = $13           ; the kernel origin o of the running pattern
st_aux  = $14           ; 1 = auxiliary 64K found
st_cpu  = $15           ; 0 NMOS 6502, 1 65C02
st_help = $16           ; help overlay on
st_s1   = $17           ; bench: first switch (low byte of $C0xx)
st_h1   = $18           ;        its hpos
st_s2   = $19           ;        second switch
st_h2   = $1A           ;        its hpos (smaller than h1 = next line)
st_l    = $1B           ;        first line
st_n    = $1C           ;        number of lines
st_p    = $1D           ;        period
st_fld  = $1E           ;        field being edited, 0-6
st_gen  = $1F           ; +1 at each kernel start
em      = $20           ; emit pointer
padl    = $22
padh    = $23
cp      = $24           ; picture command pointer
desc    = $26           ; current pattern descriptor
lines   = $28           ; scanlines per frame (2 bytes)
fcyc    = $2A           ; cycles per frame (2 bytes)
pos     = $2C
kidx    = $2D
nkind   = $2E
o_      = $2F
estn    = $30
vr1     = $31
vr2     = $32
mcount  = $33
lastkey = $34
dnum    = $35
grp     = $36
inlist  = $37
pg      = $38
hp      = $39
hx      = $3A
hy      = $3B
pflags  = $3C
vfirst  = $3D
vlast   = $3E
rec_op  = $3F
ln      = $40           ; 2 bytes
hook    = $42
emit_y  = $43
st_enh  = $44
y0v     = $45
y1v     = $46
x0v     = $47
x1v     = $48
bev     = $49
bov     = $4A
seqn    = $4B
seqm    = $4C
num     = $4D           ; 2 bytes
cnt     = $4F
sbp     = $50           ; string builder: buffer pointer (2)
tmp     = $52           ; 2
ch_     = $54
hkbase  = $55
hkn     = $56
hmk_y0  = $57
hmk_y1  = $58
hk_cnt  = $E0
hk_period = $E1
hk_k    = $E2
hk_op   = $E3           ; 2
hk_lv   = $E5           ; 2
hk_en   = $E7           ; 2
hk_lvc  = $E9
hk_enc  = $EA
hk_rs   = $EB           ; 2 (also the harmless zp of the BIT pads)
hk_p1   = $ED           ; 2
hk_p2   = $EF           ; 2
ptab    = $80           ; 32 pointers $C000+sw, index sw & $1F, for LDA (zp),Y
auxrd   = $C0           ; a 10-byte routine that reads aux $0C00

; ── macros ──────────────────────────────────────────────────────────────────
.macro PADC n                   ; exactly n cycles (n = 0 or n >= 2)
    .if (n) = 0
    .elseif (n) = 1
        .error "PADC: one cycle cannot be padded"
    .elseif ((n) .mod 2) = 1
        bit hk_rs
        .repeat ((n) - 3) / 2
            nop
        .endrep
    .else
        .repeat (n) / 2
            nop
        .endrep
    .endif
.endmacro

.macro BRS op, target           ; a timed branch: never across a page
        op target
        .assert >(*) = >(target), error, "timed branch crosses a page"
.endmacro

.macro STR s
        .byte .strlen(s), s
.endmacro

.macro LDAX addr
        lda #<(addr)
        ldx #>(addr)
.endmacro

