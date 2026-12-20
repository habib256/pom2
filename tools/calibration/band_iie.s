;
; band_iie.s — the //e disk's group G, "TEXT BAND": the band screens' line
; routines (built at run time from six bytes per screen, D_BN..), the
; numbers each screen shows (COMPUTED by this disk's own rule, never what a
; monitor does), the live lab G1, the start page, contents page 2, the
; QUICK TEST (one key per screen) and its result code. docs/calibration_disk.md
; § G and § Quick test. The //c build does not include this file.
;
; Most of it runs from the language card (segment LCCODE, copied there at
; start by machine_iie.s): main RAM $6000-$BFFF was full.
;
; ── what a band screen does (patterns.py, band_lines, is the same rule) ─────
; n TEXT lines end at line `bottom`-1 (96, or 192 with M_LOW); hpos may be
; negative: -2 = hpos 63 of the line above.
;   FULL  first line TEXT ON at (before ? g : t); other lines nothing; exit
;         line (`bottom`) TEXT OFF at e.
;   KEPT  first line before ? (ON at g, ON at t) : (ON at t); other lines
;         OFF at g, ON at t; exit OFF at e.
; The origin o = min(g, e) - 9, so every access sits at body cycle 3-32 of
; its line's routine (kernel.s): one routine per line, both accesses of a
; kept line in it, the first and exit lines with their own. The base state
; at line 192 starts at hpos min(g, e).

; ── descriptor bytes of a band screen (patterns.py write_inc) ──────────────
D_BN    = 18
M_KEPT  = 1
M_BEFORE = 2
M_COL80 = 4
M_FRINGE = 8
M_LAB   = $10
M_LOW   = $20

; ── zero page ($59-$7F: free in the engine) ─────────────────────────────────
bn      = $59           ; the band being shown: n, mode, g, t, e, k
bm      = $5A
bg      = $5B
bt      = $5C
be      = $5D
bk      = $5E
lab_n   = $5F           ; the lab's live values, same order
lab_m   = $60
lab_g   = $61
lab_t   = $62
lab_e   = $63
lab_k   = $64
lab_fld = $65           ; 0 N, 1 schedule, 2 G, 3 T, 4 E, 5 entry, 6 K
film    = $66           ; 0 off, 1 running, 2 held
filmc   = $67           ; frames to the next step
c_s1    = $68           ; COMPUTED burst states: first band line
c_sr    = $69           ;   the other band lines
c_sx    = $6A           ;   the line after the band (192 when M_LOW)
c_nob   = $6B           ;   lines with no burst state in the frame
c_trap  = $6C           ;   1 = the luma trap in on the band's text lines
q_on    = $6D           ; 1 = the quick test runs
q_idx   = $6E           ; 0 = the monitor page, 1..QUICK_N the screens
q_mode  = $6F           ; 1 = moving the marker
q_mark  = $70           ; the marker's line
q_mold  = $71           ; where it was drawn (0 = nowhere)
pl      = $72           ; 2: text list pointer
bpos    = $74           ; bit position in bitbuf
stepv   = $75           ; a lab step, signed
wlo     = $76           ; wrap range, signed
whi     = $77
bbot    = $78           ; the band's bottom line (96 or 192)
lang    = $79           ; 0 English, 2 French (V on the start page)
lp      = $7A           ; 2: a string pair
fld_cur = $7C           ; the lab field being written
fld_at  = $7D           ; where it starts in sbuf

LAB_FILM_N = 24         ; the film steps N through 1..24

.macro TL col, row, s           ; a text line for plist
        .byte col, row, .strlen(s), s
.endmacro

        .segment "BSS2"
ginfo:  .res 3 * 40             ; the three rows under the picture (len + 39)
q_ans:  .res 16                 ; 0 = monitor, 1..15 = WHERE, or the fringe answer
q_what: .res 16                 ; 1..15 = WHAT (a disturbed colour screen)
bitbuf: .res 16
codebuf: .res 36                ; the code as shown (len + 35)
aux_rd: .res 5                  ; first probe, including transient failures
aux_first: .res 5
aux_retry: .res 1                ; accepted only after two clean rechecks

; ════════════════════════════════════════════════════════════════════════════
        .segment "LCCODE"
; ── the film hook (timed, 53 cycles; kernel.s hook 4, line 201) ─────────────
hk_film:
        lda film                ; 3
        cmp #1                  ; 2    5
        BRS bne, @no            ; 2|3
        dec filmc               ; 5    12
        BRS beq, @go            ; 2    14
        PADC 39
        rts
@go:    jmp film_step
@no:    PADC 45                 ;      8 + 45
        rts

; ── the band's line routines (compile, kernel.s) ────────────────────────────
band_load:                      ; bn..bk from the descriptor, or the lab's
        ldy #D_BN + 1
        lda (desc),y
        and #M_LAB
        bne @lab
        ldx #0
        ldy #D_BN
@c:     lda (desc),y
        sta bn,x
        iny
        inx
        cpx #6
        bne @c
        jmp @bot
@lab:   ldx #5
@l:     lda lab_n,x
        sta bn,x
        dex
        bpl @l
        lda bm
        ora #M_LAB
        sta bm
@bot:   lda bm
        and #M_LOW
        beq :+
        lda #192 - 96
:       clc
        adc #96
        sta bbot
        rts

bmin:   lda bg                  ; A = min(g, e), signed (both in -2..16)
        sec
        sbc be
        bmi :+
        lda be
        rts
:       lda bg
        rts

band_prepare:
        lda q_on                ; the quick test: a key typed while this
        beq :+                  ; picture was drawn is dropped — an answer
        sta KBDSTRB             ; counts only once the picture is up
:       jsr band_load
        jsr bmin
        sec
        sbc #9
        sta o_
        ldx #0                  ; kind 0: a kept line: OFF at g, ON at t
        lda #2
        jsr fk_put
        lda bg
        jsr fk_put
        lda #$50
        jsr fk_put
        jsr fk_t51
        lda bm                  ; kind 1: the first line
        and #M_KEPT
        beq @f1
        lda bm
        and #M_BEFORE
        beq @k1a
        lda #2                  ; kept, before: ON at g, ON at t
        jsr fk_put
        lda bg
        jsr fk_put
        lda #$51
        jsr fk_put
        jsr fk_t51
        jmp @k2
@k1a:   lda #1                  ; kept, after: ON at t
        jsr fk_put
        jsr fk_t51
        jmp @k2
@f1:    lda #1                  ; full: ON at (before ? g : t)
        jsr fk_put
        lda bm
        and #M_BEFORE
        beq :+
        lda bg
        jsr fk_put
        lda #$51
        jsr fk_put
        jmp @k2
:       jsr fk_t51
@k2:    lda #1                  ; kind 2: the exit, OFF at e
        jsr fk_put
        lda be
        jsr fk_put
        lda #$50
        jsr fk_put
        ldy #0                  ; kind 3: the base, body-relative
@b:     lda base_kind,y
        cpy #12
        bne :+
        lda bm                  ; 80COL ON for an 80-column band
        and #M_COL80
        lsr a
        lsr a
        ora #$0C
:       jsr fk_put
        iny
        cpy #17
        bne @b
        lda #<fkbuf
        sta p1
        lda #>fkbuf
        sta p1+1
        lda #4
        sta nkind
        ldx #191                ; the lines
        lda #$FF
@cl:    sta linekind,x
        dex
        cpx #$FF
        bne @cl
        lda bn
        beq @done
        lda bbot
        sec
        sbc bn
        tax
        lda #1
        sta linekind,x
        lda bm
        and #M_KEPT
        beq @ex
@kl:    inx
        cpx bbot
        bcs @ex
        lda #0
        sta linekind,x
        jmp @kl
@ex:    ldx bbot
        cpx #192
        bcs @done
        lda #2
        sta linekind,x
@done:  rts
fk_t51: lda bt
        jsr fk_put
        lda #$51
fk_put: sta fkbuf,x
        inx
        rts
base_kind:                      ; n | $80, then (body cycle, switch) x 8
        .byte $88, 3, $50, 7, $52, 11, $54, 15, $57, 19, $5F, 23, $0C, 27, $0E, 31, $00

; ── the disk's own rule (ColourBurst.h): burst states 13-16, an access at h
;    seen from state h+1; the trap samples graphics at sync from accesses at
;    hpos <= 7 ──────────────────────────────────────────────────────────────
clamp4: bmi @z                  ; A signed -> 0..4
        cmp #5
        bcc @r
        lda #4
@r:     rts
@z:     lda #0
        rts

band_calc:
        lda #0
        sta c_s1
        sta c_sr
        sta c_sx
        sta c_nob
        sta c_trap
        lda bn
        bne :+
        rts
:       lda bm                  ; the first line: ON at (before ? g : t)
        and #M_BEFORE
        beq :+
        lda bg
        .byte $2C
:       lda bt
        pha
        sec
        sbc #12
        jsr clamp4
        sta c_s1
        pla                     ; its trap: in unless that access is <= 7
        bmi :+
        cmp #8
        bcc :+
        inc c_trap
:
        lda bm
        and #M_KEPT
        beq @sx
        lda bt                  ; kept: states max(13, g+1) .. min(16, t)
        cmp #17
        bcc :+
        lda #16
:       sta t0
        lda bg
        clc
        adc #1
        bmi @lo
        cmp #13
        bcs :+
@lo:    lda #13
:       sta t1
        lda t0
        sec
        sbc t1
        clc
        adc #1
        jsr clamp4
        sta c_sr
@sx:    lda bn                  ; n >= 2: the band's text lines are the rest
        cmp #2
        bcc @x
        lda #0                  ; full: TEXT at sync, trap out
        sta c_trap
        lda bm
        and #M_KEPT
        beq @x
        lda bg                  ; kept: OFF at g <= 7 puts the trap in
        bmi :+
        cmp #8
        bcs @x
:       inc c_trap
@x:     lda bbot                ; the exit: OFF at e (at 192: the base, min)
        cmp #192
        bcc :+
        jsr bmin
        .byte $2C
:       lda be
        sta t0
        lda #16
        sec
        sbc t0
        jsr clamp4
        sta c_sx
        lda c_s1                ; the lines with no burst state
        bne :+
        inc c_nob
:       lda c_sx
        bne :+
        inc c_nob
:       lda c_sr
        bne @nd                 ; (full: the rest are 0 too)
        ldx bn
        dex
        txa
        clc
        adc c_nob
        sta c_nob
@nd:    rts

; ── languages ───────────────────────────────────────────────────────────────
; The start page, the quick test, the result page and the lab speak English
; or French (V on the start page; kept until power-off). A string pair is
; two addresses, English then French; lpick returns the one of `lang`.
.macro LS name, en, fr
.local e_, f_
name:   .addr e_, f_
e_:     STR en
f_:     STR fr
.endmacro

lpick:  sta lp                  ; A/X = a pair -> A/X = the string in `lang`
        stx lp+1
        ldy lang
        lda (lp),y
        pha
        iny
        lda (lp),y
        tax
        pla
        rts
sb_l:   jsr lpick               ; append the pair's string
        jmp sb_strax
plist_l:                        ; a pair of text lists
        jsr lpick
        jmp plist

; ── the rows: top (rowbuf 0-2) and bottom ───────────────────────────────────
; draw_header (screens.s) calls band_head first: C set = it made rows 0-2
; (the quick test and the lab; a fixed screen keeps the engine's rows).
band_head:
        jsr band_load
        jsr band_calc
        lda q_on
        bne @q
        lda bm
        and #M_LAB
        bne @lab
        clc
        rts
@q:     jsr sb_reset            ; QUICK TEST 5/15
        LDAX ls_quick
        jsr sb_l
        lda q_idx
        jsr sb_dec2z
        lda #'/'
        jsr sb_char
        lda #QUICK_N
        jsr sb_dec2z
        ldx #0
        jsr row23
        jsr sb_reset            ; what to look at
        lda bm
        and #M_FRINGE
        beq :+
        LDAX ls_itext
        jmp @i
:       lda bm
        and #M_LOW
        beq :+
        LDAX ls_ilow
        jmp @i
:       LDAX ls_ibars
@i:     jsr sb_l
        ldx #1
        jsr row23
        jsr sb_reset
        LDAX ls_qkeys
        jsr sb_l
        ldx #2
        jsr row23
        sec
        rts
@lab:   jsr sb_reset            ; COMPUTED: TRAP OUT  FILM
        LDAX ls_comp
        jsr sb_l
        LDAX ls_trin
        ldy c_trap
        bne :+
        LDAX ls_trout
:       jsr sb_l
        ldx film
        beq :+
        lda film_lo-1,x
        ldy film_hi-1,x
        tax
        tya
        jsr sb_l
:       ldx #0
        jsr row23
        jsr sb_reset            ; NO BURST 13 LINES ODD
        LDAX ls_nob
        jsr sb_l
        lda c_nob
        jsr sb_dec2z
        LDAX ls_lines
        jsr sb_l
        lda c_nob
        lsr a
        LDAX ls_even
        bcc :+
        LDAX ls_odd
:       jsr sb_l
        ldx #1
        jsr row23
        jsr sb_reset            ; STATES 1ST0 REST0 END4
        LDAX ls_states
        jsr sb_l
        lda c_s1
        jsr dig
        LDAX ls_rest
        jsr sb_l
        lda bn
        cmp #2
        lda #'-'
        bcc :+
        lda c_sr
        ora #'0'
:       jsr sb_char
        LDAX ls_end
        jsr sb_l
        lda c_sx
        jsr dig
        ldx #2
        jsr row23
        sec
        rts
dig:    ora #'0'
        jmp sb_char
row23:  stx t3                  ; pad sbuf to 23, keep it as header row X
        jsr pad23
        ldx t3
        jmp save_row
film_lo: .byte <ls_film, <ls_hold
film_hi: .byte >ls_film, >ls_hold

pad23:  lda #23
        .byte $2C
pad35:  lda #35
        .byte $2C
pad39:  lda #39
padto:  sta t4                  ; pad sbuf with spaces to A characters
@p:     lda sbuf
        cmp t4
        bcs :+
        lda #' '
        jsr sb_char
        jmp @p
:       rts

sb_strax:                       ; append the string at A/X (lo/hi)
        sta p2
        stx p2+1
        jmp sb_str
sb_strxa:                       ; the same, X/A
        stx p2
        sta p2+1
        jmp sb_str
sb_dec2z:                       ; A < 100, no leading zero
        cmp #10
        bcs :+
        ora #'0'
        jmp sb_char
:       jmp sb_dec2
sb_hpos:                        ; a signed hpos as the beam counts it (63, 64, 0..)
        tax
        bpl :+
        clc
        adc #65
:       jmp sb_dec2

; band_tail: after the header — the k lines, the rows below, the marker.
; A fixed screen: three rows of 35 at byte 5 (past the line numbers), lines
; 161/171/181. The quick test and the lab: the "panel" — lines 156-191
; cleared (no line marks), three rows of 39 at byte 1, lines 157/169/181,
; two blank lines between them; the picture above ends at line 155.
band_tail:
        jsr kzone
        lda #0
        sta pg
        lda q_on
        bne @panel
        lda bm
        and #M_LAB
        bne @panel
        lda bm                  ; a band at the bottom: rows over 128-159
        and #M_LOW
        beq @rows
        lda #128
        ldx #160
        jsr hclear
@rows:  ldx #0
@r:     stx cnt
        jsr info_row
        jsr pad35
        ldx cnt
        lda bm
        and #M_LOW
        beq :+
        txa
        clc
        adc #3
        tax
:       lda g_y,x
        ldy #5
        jsr keep_draw
        ldx cnt
        inx
        cpx #3
        bne @r
        rts
@panel: lda #156
        ldx #192
        jsr hclear
        lda q_on                ; the quick test names the colour strip, in
        beq :+                  ; white under it (lines 41-50; the highest
        jsr sb_reset            ; band, n 40, starts at 56)
        LDAX ls_ref
        jsr sb_l
        lda #<sbuf
        sta p2
        lda #>sbuf
        sta p2+1
        lda #41
        sta hy
        lda #5
        sta hx
        jsr pstr
:
        lda bm                  ; at the bottom: the panel over 128-155 too
        and #M_LOW
        beq :+
        lda #128
        ldx #156
        jsr hclear
:       ldx #0
@p:     stx cnt
        jsr sb_reset
        lda q_on
        beq @lab
        jsr quick_row
        jmp @dp
@lab:   jsr lab_row
@dp:    jsr pad39
        ldx cnt
        lda bm
        and #M_LOW
        beq :+
        txa
        clc
        adc #3
        tax
:       lda p_y,x
        ldy #1
        jsr keep_draw
        ldx cnt
        inx
        cpx #3
        bne @p
        ; the marker: a white line, one scanline high, on both sides of the
        ; bars (a six-line block on the right until a tester asked which edge
        ; counted; two ends that touch the bars are easier to carry across)
        lda q_mold
        beq @new
        ldx #0
        jsr markln
        lda #0
        sta q_mold
@new:   lda q_on
        beq @nm
        lda q_mode
        cmp #1
        bne @nm
        lda q_mark
        sta q_mold
        ldx #$7F
        jmp markln
@nm:    rts
g_y:    .byte 161, 171, 181, 131, 141, 151
p_y:    .byte 157, 169, 181, 130, 142, 154

markln: stx t2                  ; line A: X in bytes 35-38, and byte 4 (from
        sta y0v                 ; line 128 the blocks take bytes 4-35: 36-38)
        jsr rowptr
        ldy #36
        lda y0v
        cmp #128
        lda t2
        bcs :+
        ldy #4
        sta (p0),y
        ldy #35
:       sta (p0),y
        iny
        cpy #39
        bne :-
        rts

hclear: sta y0v                 ; HGR page 1 lines A .. X-1, all 40 bytes
        stx t3
@l:     jsr rowptr
        lda #0
        ldy #39
:       sta (p0),y
        dey
        bpl :-
        inc y0v
        lda y0v
        cmp t3
        bcc @l
        rts

; keep_draw: sbuf -> ginfo row `cnt` (for the ctest), then drawn at byte Y,
; line A, page 1; a character with bit 7 set is underlined (the lab's
; current field).
keep_draw:
        sta hy
        sty hx
        ldx cnt
        ldy g_off,x
        ldx #0
:       lda sbuf,x
        sta ginfo,y
        iny
        inx
        cpx #40
        bne :-
        lda #<sbuf
        sta p2
        lda #>sbuf
        sta p2+1
pstr:   ldy #0                  ; (p2) at hx, hy, page pg; bit 7 = underlined
        lda (p2),y
        sta t5
        lda #1
        sta t6
@c:     lda t6
        cmp t5
        beq :+
        bcs @d
:       ldy t6
        lda (p2),y
        jsr pchar
        inc hx
        inc t6
        jmp @c
@d:     rts
pchar:  pha                     ; bit 7: underlined (two lines below the row)
        jsr glyph               ; (it masks bit 7 away)
        pla
        and #$80
        sta t3
        lda hx
        cmp #40
        bcs @d
        lda t3
        beq :+
        lda #$7F
        sta t2
        lda hy
        clc
        adc #10
        sta y0v
        jsr hput
        inc y0v
        jsr hput
:       lda #0
        sta t1
@r:     ldy t1
        lda (tmp),y
        tax
        lda exp8,x
        sta t2
        lda t1
        asl a
        clc
        adc hy
        sta y0v
        jsr hput
        inc y0v
        jsr hput
        inc t1
        lda t1
        cmp #5
        bne @r
@d:     rts
g_off:  .byte 0, 40, 80

kzone:                          ; lines 96..111: black for the first k, bars after
        lda bm
        and #M_LOW
        bne @d
        lda #0
        sta pg
        lda #120                ; a bar line to copy from
        sta y0v
        jsr rowptr
        lda p0
        sta tmp
        lda p0+1
        sta tmp+1
        ldx #96
@l:     stx y0v
        jsr rowptr
        ldy #5
@b:     txa
        sec
        sbc #96
        cmp bk
        lda #0
        bcc :+
        lda (tmp),y
:       sta (p0),y
        iny
        cpy #35
        bne @b
        ldx y0v
        inx
        cpx #112
        bne @l
@d:     rts

; A fixed screen's rows (English), numbers the ctest compares with ColourBurst.h:
;   COMPUTED  N13 NO BURST 13 ODD
;   STATES 1ST 0 REST 0 EXIT 4 TRAP OUT
;   FULL  G02  T19  E02  BEFORE  K00
info_row:
        jsr sb_reset
        cpx #1
        beq @r1
        bcc :+
        jmp @r2
:       LDAX s_comp
        jsr sb_strax
        lda #' '
        jsr sb_char
        lda #'N'
        jsr sb_char
        lda bn
        jsr sb_dec2
        LDAX s_nob
        jsr sb_strax
        lda c_nob
        jsr sb_dec2
        lda c_nob
        lsr a
        lda #<s_even
        ldx #>s_even
        bcc :+
        lda #<s_odd
        ldx #>s_odd
:       jmp sb_strax
@r1:    lda bn
        bne :+
        LDAX s_noband
        jmp sb_strax
:       LDAX s_st1
        jsr sb_strax
        lda c_s1
        jsr dig
        LDAX s_rest
        jsr sb_strax
        lda bn
        cmp #2
        lda #'-'
        bcc :+
        lda c_sr
        ora #'0'
:       jsr sb_char
        LDAX s_exit
        jsr sb_strax
        lda c_sx
        jsr dig
        LDAX s_trap
        jsr sb_strax
        lda #<s_in
        ldx #>s_in
        ldy c_trap
        bne :+
        lda #<s_out
        ldx #>s_out
:       jmp sb_strax
@r2:    lda #' '
        jsr sb_char
        jsr sched_name
        jsr sb_l
        lda #' '
        jsr sb_char
        lda #'G'
        ldy bg
        jsr fld_hpos
        lda #'T'
        ldy bt
        jsr fld_hpos
        lda #'E'
        ldy be
        jsr fld_hpos
        LDAX ls_after
        lda bm
        and #M_BEFORE
        beq :+
        LDAX ls_before
        .byte $2C
:       LDAX ls_after
        jsr sb_l
        lda #' '
        jsr sb_char
        lda #'K'
        ldy bk
fld_hpos:                       ; "G63 " from A = letter, Y = signed hpos
        sty t4
        jsr sb_char
        lda t4
        jsr sb_hpos
        lda #' '
        jmp sb_char

sched_name:                     ; A/X = a pair: FULL / A / B / KEPT
        lda bm
        and #M_KEPT
        bne :+
        LDAX ls_full
        rts
:       lda bt
        cmp #19
        bne @k
        lda be
        cmp #2
        bne @k
        lda bg
        cmp #2
        bne :+
        LDAX ls_a
        rts
:       cmp #10
        bne @k
        LDAX ls_b
        rts
@k:     LDAX ls_kept
        rts

; The lab's panel: two rows of settings, the current one underlined, then the keys.
;   LINES 13  SCHEDULE FULL  ENTRY BEFORE
;   OFF AT 02  ON AT 19  EXIT 02  GAP 00
lab_row:
        lda cnt
        beq @r0
        cmp #1
        beq @r1
        LDAX ls_labkeys
        jmp sb_l
@r0:    ldy #0                  ; LINES 13
        LDAX ls_flines
        jsr fld_label
        lda bn
        jsr sb_dec2
        jsr fld_end
        ldy #1                  ; SCHEDULE FULL
        LDAX ls_fsched
        jsr fld_label
        jsr sched_name
        jsr sb_l
        jsr fld_end
        ldy #5                  ; ENTRY BEFORE
        LDAX ls_fentry
        jsr fld_label
        lda bm
        and #M_BEFORE
        beq :+
        LDAX ls_before
        .byte $2C
:       LDAX ls_after
        jsr sb_l
        jmp fld_end
@r1:    ldy #2
        LDAX ls_foff
        jsr fld_label
        lda bg
        jsr sb_hpos
        jsr fld_end
        ldy #3
        LDAX ls_fon
        jsr fld_label
        lda bt
        jsr sb_hpos
        jsr fld_end
        ldy #4
        LDAX ls_fexit
        jsr fld_label
        lda be
        jsr sb_hpos
        jsr fld_end
        ldy #6
        LDAX ls_fgap
        jsr fld_label
        lda bk
        jsr sb_dec2
fld_end:                        ; the field's characters underlined if current
        lda fld_cur
        cmp lab_fld
        bne @sp
        ldx fld_at
@i:     cpx sbuf
        bcs @sp
        lda sbuf+1,x
        ora #$80
        sta sbuf+1,x
        inx
        bne @i
@sp:    lda #' '
        jmp sb_char
fld_label:                      ; field Y starts: its label (pair A/X), a space
        sty fld_cur
        ldy sbuf
        sty fld_at
        jsr sb_l
        lda #' '
        jmp sb_char

; The quick test's panel: two cells a row, never a choice split.
quick_row:
        lda q_mode              ; 12 bytes a mode: three rows of two pairs
        asl a
        asl a
        sta t3
        asl a
        clc
        adc t3
        sta t3
        lda bm
        and #M_FRINGE
        beq :+
        lda #36                 ; the fringe question
        sta t3
:       lda cnt
        asl a
        asl a
        clc
        adc t3
        sta t7
        tax
        lda qcell,x
        ldy qcell+1,x
        jsr cell_ay
        lda q_mode              ; the marker's line, live: LINE 104
        cmp #1
        bne :+
        lda cnt
        cmp #2
        bne :+
        lda q_mark
        jsr sb_dec3
:       lda #20
        jsr padto
        ldx t7
        lda qcell+2,x
        ldy qcell+3,x
cell_ay:                        ; A/Y = a pair (Y = 0: nothing)
        cpy #0
        beq :+
        pha
        tya
        tax
        pla
        jmp sb_l
:       rts
; mode 0 (where), 1 (marker), 2 (what), then the fringe question:
; three rows of (left cell, right cell), each a string pair or 0.
qcell:  .addr ls_w0, ls_w1, ls_w2, ls_w3, ls_wq, 0
        .addr ls_m0, ls_m3, ls_m1, ls_m5, ls_m4, 0
        .addr ls_h0, 0, ls_h1, ls_h2, ls_h3, ls_wq
        .addr ls_f0, ls_f1, ls_f2, ls_f3, ls_f4, ls_wq

; ── keys (screens.s dispatch calls g_dispatch first) ────────────────────────
; It returns only when the key is not its own; otherwise it jumps away. A key
; pressed while a picture is redrawn waits in the keyboard latch (one key) and
; is taken by the kernel's key poll once the picture is back — except in the
; quick test, which drops it (band_prepare): an answer counts only once its
; picture is up.
g_dispatch:
        lda inlist
        beq @scr
        asl a
        tax
        lda gd_tab-1,x
        pha
        lda gd_tab-2,x
        pha
        rts
@scr:   lda q_on
        beq :+
        jmp ck_quick
:       bit pflags
        bvc @no
        lda bm
        and #M_LAB
        beq @no
        jmp ck_lab
@no:    rts
gd_tab: .addr ck_contents-1, ck_start-1, ck_result-1, ck_monitor-1, ck_labhelp-1

ck_contents:
        lda lastkey
        cmp #$09
        bne @q
        lda st_cur
        cmp #G_FIRST
        lda #G_FIRST
        bcc :+
        lda #0
:       sta st_cur
        jsr find_group
        jmp contents
@q:     jmp menu_key
menu_key:                       ; Q, L, R from a list page
        cmp #'Q'
        bne :+
        jmp quick_start
:       cmp #'L'
        bne :+
        jmp lab_go
:       cmp #'R'
        bne :+
        jmp result_page
:       rts
ck_start:                       ; Q L R, V the language, ESC the contents; a
        lda lastkey             ; letter and digits go to that screen
        cmp #'V'
        bne :+
        lda lang
        eor #2
        sta lang
        jmp start_page
:       jsr menu_key
        cmp #$1B
        bne @w
        lda #0
        sta st_cur
        jsr find_group
        jmp contents
@w:     rts
ck_result:
        lda lastkey
        jsr menu_key
        jsr is_back             ; back to the question it came from
        bne @e
        lda q_idx
        beq @w
        cmp #QUICK_N + 1
        bcc :+
        dec q_idx
:       lda #1
        sta q_on
        jmp q_show
@e:     lda lastkey
        cmp #$1B
        bne @w
        lda #G_FIRST
        sta st_cur
        jsr find_group
        jmp contents
@w:     jmp wait_key
ck_monitor:
        lda lastkey
        ldx #3
:       cmp mon_keys,x
        beq @set
        dex
        bpl :-
        cmp #$1B
        bne :+
        jmp q_quit
:       jsr is_back
        bne @w
        lda #0
        sta q_on
        jmp start_page
@w:     jmp wait_key
@set:   stx q_ans
        lda #1
        sta q_idx
        jmp q_show
mon_keys: .byte 'J', 'P', 'O', ' '

is_back:                        ; Z set for DELETE or left arrow
        cmp #$7F
        beq :+
        cmp #$08
:       rts

; The quick test. A colour screen asks WHERE (0 all in colour, 1 the top —
; then the marker, RETURN —, 2 all below the band, 3 the whole screen, ?,
; SPACE), then, when something is disturbed, WHAT (G grey, H wrong hues,
; B both, ?). A fringe screen: 0 none, 1 slight, 2 strong, ?, SPACE.
; Stored: q_ans = WHERE (0-59 the marker's line - 96, 60 colour, 61 below,
; 62 whole, 63 not sure, 64 not answered) or the fringe answer (0-4);
; q_what = WHAT (0 grey, 1 hues, 2 both, 3 not sure).
ck_quick:
        lda lastkey
        ldx q_mode
        beq ck_where
        dex
        beq @mk
        ; WHAT
        ldx #3
:       cmp what_keys,x
        beq @wh
        dex
        bpl :-
        cmp #'/'
        beq @wq
        cmp #' '
        beq @wq
        cmp #$1B
        beq @back
        jsr is_back
        bne q_again
@back:  lda #0                  ; back to WHERE
        sta q_mode
        jmp q_redraw
@wq:    ldx #3
@wh:    txa
        ldx q_idx
        sta q_what,x
        jmp q_next
@mk:    jsr step_of             ; the marker
        bcc @mk1
        lda q_mark
        clc
        adc stepv
        cmp #96
        bcs :+
        lda #96
:       cmp #156
        bcc :+
        lda #155
:       sta q_mark
        jmp q_redraw
@mk1:   cmp #$0D
        bne :+
        lda q_mark
        sec
        sbc #96
        jmp q_where
:       cmp #$1B
        beq @back
        jsr is_back
        beq @back
q_again:
        jmp run_kernel
q_redraw:
        jsr band_tail
        sta KBDSTRB             ; (as band_prepare: no early answer)
        jmp run_kernel
what_keys: .byte 'G', 'H', 'B', '?'

ck_where:
        jsr is_back
        bne :+
        jmp q_back
:       cmp #$1B
        bne :+
        jmp q_quit
:       ldx #4                  ; skip / not sure
        cmp #' '
        beq @sk
        dex
        cmp #'?'
        beq @sk
        cmp #'/'
        bne @dig
@sk:    lda bm
        and #M_FRINGE
        bne :+
        txa
        clc
        adc #60                 ; colour: 63 not sure, 64 not answered
        jmp q_store
:       txa
        jmp q_store
@dig:   sec
        sbc #'0'
        bcc q_again
        tax
        lda bm
        and #M_FRINGE
        beq @col
        cpx #3
        bcs q_again
        txa
        jmp q_store
@col:   cpx #4
        bcs q_again
        txa
        beq @c0
        cpx #1
        beq @m
        clc                     ; 2 all below, 3 whole: 61, 62
        adc #59
        jmp q_where
@c0:    lda #60
        jmp q_store
@m:     ldx q_idx               ; the marker, where the last answer put it
        lda q_ans,x
        cmp #60
        bcc :+
        lda #8
:       clc
        adc #96
        sta q_mark
        lda #1
        sta q_mode
        jmp q_redraw
q_where:                        ; a disturbed WHERE: keep it, ask WHAT
        ldx q_idx
        sta q_ans,x
        lda #2
        sta q_mode
        jmp q_redraw

q_store:
        ldx q_idx
        sta q_ans,x
q_next: inc q_idx
        lda q_idx
        cmp #QUICK_N + 1
        bcc q_show
        lda #0
        sta q_on
        jmp result_page

q_back: dec q_idx
        bne q_show
        jmp monitor_page
q_show: lda #0
        sta q_mode
        sta q_mold
        lda q_idx
        clc
        adc #G_FIRST
        sta st_cur
        jsr find_group
        lda #0
        sta dnum
        jmp show
q_quit: lda #0                  ; ESC: the result page, with what is answered
        sta q_on                ; (from the monitor page: group G's contents)
        lda q_idx
        beq :+
        jmp result_page
:
        lda #G_FIRST
        sta st_cur
        jsr find_group
        jmp contents

step_of:                        ; + = > . < , - _ : C set, stepv = the step
        ldx #7
:       cmp step_keys,x
        beq @f
        dex
        bpl :-
        clc
        rts
@f:     lda step_vals,x
        sta stepv
        sec
        rts
step_keys: .byte '+', '=', '-', '_', '>', '.', '<', ','
step_vals: .byte 1, 1, $FF, $FF, 8, 8, $F8, $F8

q_clear:                        ; nothing answered (also at boot: R, the
        lda #0                  ; result page, may come before any test)
        sta q_idx
        lda #3
        sta q_ans
        ldx #1
@a:     stx t0
        jsr qdesc
        ldy #D_BN + 1
        lda (p2),y
        and #M_FRINGE
        ldy #64
        cmp #0
        beq :+
        ldy #4
:       tya
        ldx t0
        sta q_ans,x
        lda #3
        sta q_what,x
        inx
        cpx #QUICK_N + 1
        bne @a
        rts
quick_start:
        jsr q_clear
        lda #1
        sta q_on
monitor_page:
        lda #4
        sta inlist
        lda #0
        sta q_idx
        jsr video_text
        jsr cls_text
        LDAX tp_monitor
        jsr plist_l
        jmp wait_key

qdesc:                          ; p2 = the descriptor of quick screen X
        txa
        clc
        adc #G_FIRST
        tax
        lda pattab_lo,x
        sta p2
        lda pattab_hi,x
        sta p2+1
        rts

; ── the lab ─────────────────────────────────────────────────────────────────
lab_init:
        ldx #5
:       lda lab_default,x
        sta lab_n,x
        dex
        bpl :-
        lda #0
        sta lab_fld
        sta film
        sta q_on
        sta lang                ; English until V
        rts
lab_default: .byte 13, M_BEFORE, 2, 19, 2, 0     ; n, mode, g, t, e, k

lab_go: lda #0
        sta q_on
        lda #G_FIRST
        sta st_cur
        jsr find_group
        lda #0
        sta dnum
        jmp show

ck_lab: lda lastkey
        cmp #'?'                ; the help page
        bne :+
        jmp lab_help
:       cmp #$0B                ; up / down: the field
        bne :+
        ldx lab_fld
        dex
        bpl @sf
        ldx #6
        bne @sf
:       cmp #$0A
        bne :+
        ldx lab_fld
        inx
        cpx #7
        bcc @sf
        ldx #0
@sf:    stx lab_fld
        jmp lab_refresh
:       cmp #'S'
        beq @ab
        cmp #$09
        bne :+
@ab:    jsr lab_ab
        jmp lab_refresh
:       cmp #'R'
        bne :+
        lda film
        beq @run
        lda #0
        sta film
        jmp lab_refresh
@run:   lda #1
        sta lab_n
        sta film
        jsr film_reload
        jmp lab_refresh
:       cmp #'H'
        bne :+
        lda film
        beq @no
        eor #3                  ; 1 <-> 2
        sta film
        jmp lab_refresh
:       jsr step_of
        bcc @no
        jsr lab_step
        jmp lab_refresh
@no:    rts

lab_help:                       ; text, any key back to the lab as it was
        lda #5
        sta inlist
        jsr video_text
        jsr cls_text
        LDAX tp_labhelp
        jsr plist_l
        jmp wait_key
ck_labhelp:
        jmp lab_go

lab_ab: lda lab_m               ; A -> B, anything else -> A
        ora #M_KEPT
        and #<~M_BEFORE
        sta lab_m
        ldx #2
        lda lab_g
        cmp #2
        bne :+
        ldx #10
:       stx lab_g
        lda #19
        sta lab_t
        lda #2
        sta lab_e
        rts

lab_step:
        ldx lab_fld
        lda fld_lo,x
        sta wlo
        lda fld_hi,x
        sta whi
        cpx #1
        beq @sch
        cpx #5
        beq @ent
        lda fld_var,x
        tax
        lda 0,x
        clc
        adc stepv
        jsr wrap
        sta 0,x
        lda lab_fld             ; keep t >= g + 4
        cmp #2
        beq @g
        cmp #3
        bne @d
        lda lab_t
        sec
        sbc #4
        cmp lab_g
        bpl @d
        sta lab_g
        rts
@g:     lda lab_g
        clc
        adc #4
        cmp lab_t
        bmi @d
        beq @d
        sta lab_t
@d:     rts
@sch:   lda #M_KEPT
        .byte $2C
@ent:   lda #M_BEFORE
        eor lab_m
        sta lab_m
        rts
fld_var: .byte lab_n, 0, lab_g, lab_t, lab_e, 0, lab_k
fld_lo:  .byte 1, 0, $FE, 14, $FE, 0, 0
fld_hi:  .byte 60, 0, 16, 24, 16, 0, 16

wrap:   sec                     ; A into wlo..whi (signed), cyclic
        sbc wlo
        sta t0
        lda whi
        sec
        sbc wlo
        clc
        adc #1
        sta t1                  ; the range
        lda t0
        bpl :+
        clc
        adc t1
:       cmp t1
        bcc :+
        sec
        sbc t1
:       clc
        adc wlo
        rts

film_reload:
        lda #100                ; 2 s: 100 frames PAL, 120 NTSC
        ldx st_std
        beq :+
        lda #120
:       sta filmc
        rts

film_step:                      ; from hk_film, out of the kernel
        ldx #$FF
        txs
        cld
        lda #0
        sta st_run
        ldx lab_n
        inx
        cpx #LAB_FILM_N + 1
        bcc :+
        ldx #1
:       stx lab_n
        jsr film_reload
lab_refresh:
        jsr draw_header
        jsr compile
        jmp run_kernel

; ── text pages ──────────────────────────────────────────────────────────────
plist:  sta pl                  ; A/X: col, row, len, chars ... $FF
        stx pl+1
plist_pl:
@l:     ldy #0
        lda (pl),y
        cmp #$FF
        beq @d
        pha
        iny
        lda (pl),y
        tay
        clc
        lda pl
        adc #2
        sta pl
        sta p0
        lda pl+1
        adc #0
        sta pl+1
        sta p0+1
        pla
        tax
        sty t3
        ldy #0
        lda (pl),y
        sec
        adc pl
        sta pl
        bcc :+
        inc pl+1
:       ldy t3
        jsr tprint
        jmp @l
@d:     rts

head2:                          ; a list (pair A/X) and the machine line on row 1
        jsr lpick
        sta pl
        stx pl+1
        jsr video_text
        jsr cls_text
        jsr plist_pl
        jsr machine_line
        ldx #0
        ldy #1
        jmp tprint_sbuf

start_page:
        lda #2
        sta inlist
        LDAX tp_start
        jsr head2
        lda st_aux
        beq @report
        lda aux_retry
        beq :+
@report:
        jsr aux_line
        ldx #0
        ldy #2
        jsr tprint_sbuf
:       jmp wait_key

contents2:                      ; group G, two columns, the current inverse
        LDAX tp_cont2
        jsr head2
        lda #0
        sta cnt
@e:     lda cnt
        clc
        adc #G_FIRST
        tax
        lda pattab_lo,x
        sta desc
        lda pattab_hi,x
        sta desc+1
        lda #4
        jsr get_str
        lda p2
        sta p0
        lda p2+1
        sta p0+1
        lda cnt
        ldx #1
        cmp #10
        bcc :+
        sbc #10
        ldx #21
:       clc
        adc #3
        tay
        lda cnt
        clc
        adc #G_FIRST
        cmp st_cur
        bne :+
        lda #1
        sta t7
        jsr tprint_inv
        jmp @n
:       jsr tprint
@n:     inc cnt
        lda cnt
        cmp #G_COUNT
        bcc @e
        ldx st_cur
        lda pattab_lo,x
        sta desc
        lda pattab_hi,x
        sta desc+1
        jmp wait_key

; ── the result page: hi-res, the code in characters four lines a pixel (to
;    copy by hand), the answers in clear below ──────────────────────────────
result_page:
        lda #3
        sta inlist
        jsr make_code
        lda #$20
        ldx #$20
        ldy #0
        jsr fillpages
        lda $C050               ; graphics, page 1, hi-res, no double hi-res
        lda $C052
        lda $C054
        lda $C057
        lda $C05F
        sta $C00C
        sta $C000
        sta $C00E
        lda #0
        sta pg
        jsr sb_reset
        LDAX ls_rtitle
        jsr sb_l
        lda #1
        ldy #1
        jsr sb_at
        ldx #0                  ; the code: groups 1-3 on line 13, 4-6 on 37
        lda #13
        jsr big17
        ldx #18
        lda #37
        jsr big17
        jsr machine_line
        lda #61
        ldy #1
        jsr sb_at
        jsr sb_reset
        LDAX ls_mon
        jsr sb_l
        ldx q_ans
        lda mon_lo,x
        ldy mon_hi,x
        tax
        tya
        jsr sb_strxa
        lda st_aux
        bne :+
        jsr aux_read
:       lda #74
        ldy #1
        jsr sb_at
        lda #1
        sta cnt
@q:     jsr ans_cell
        lda cnt                 ; column (q-1)/8, row (q-1) mod 8
        sec
        sbc #1
        ldy #1
        cmp #8
        bcc :+
        sbc #8
        ldy #21
:       sta t0
        asl a                   ; line 87 + 11 * row
        asl a
        asl a
        clc
        adc t0
        adc t0
        adc t0
        adc #87
        jsr sb_at
        inc cnt
        lda cnt
        cmp #QUICK_N + 1
        bne @q
        jsr sb_reset
        LDAX ls_rkeys
        jsr sb_l
        lda #181
        ldy #1
        jsr sb_at
        jmp wait_key
sb_at:  sta hy                  ; sbuf at byte Y, line A, page 1
        sty hx
        lda #<sbuf
        sta p2
        lda #>sbuf
        sta p2+1
        jmp pstr
mon_lo: .byte <s_jvc, <s_phil, <s_other, <s_dash
mon_hi: .byte >s_jvc, >s_phil, >s_other, >s_dash

big17:  sta hy                  ; codebuf characters X .. X+16 at line A, byte 3
        lda #3
        sta hx
        lda #17
        sta t6
@c:     stx t5
        lda codebuf+1,x
        jsr bigchar
        inc hx
        inc hx
        ldx t5
        inx
        dec t6
        bne @c
        rts
bigchar:                        ; A at byte hx, line hy: a 3x5 pixel is 4 dots x 4 lines
        jsr glyph
        lda #0
        sta t1
@r:     ldy t1
        lda (tmp),y
        tax
        lda big0,x
        sta t2
        lda big1,x
        sta t3
        lda t1
        asl a
        asl a
        clc
        adc hy
        sta y0v
        lda #4
        sta t4
@l:     jsr rowptr
        ldy hx
        lda t2
        sta (p0),y
        iny
        lda t3
        sta (p0),y
        inc y0v
        dec t4
        bne @l
        inc t1
        lda t1
        cmp #5
        bne @r
        rts
big0:   .byte $00, $00, $70, $70, $0F, $0F, $7F, $7F
big1:   .byte $00, $1E, $01, $1F, $00, $1E, $01, $1F

ans_cell:                       ; sbuf = "F16 TOP 103 GREY" for quick screen cnt
        ldx cnt
        jsr qdesc
        lda p2
        sta desc
        lda p2+1
        sta desc+1
        lda #4
        jsr get_str
        jsr sb_reset
        ldy #5                  ; the entry's short name (5 characters at most)
@c:     lda (p2),y
        cmp #' '
        beq @sp
        sty t6
        jsr sb_char
        ldy t6
        iny
        cpy #10
        bne @c
@sp:    lda #' '
        jsr sb_char
        ldx cnt
        lda q_ans,x
        sta t0
        ldy #D_BN + 1
        lda (desc),y
        and #M_FRINGE
        beq @col
        lda t0
        asl a
        tax
        lda frw,x
        ldy frw+1,x
        jmp cell_ay
@col:   lda t0
        cmp #60
        bcs :+
        LDAX ls_top             ; TOP 103 GREY
        jsr sb_l
        lda t0
        clc
        adc #96
        jsr sb_dec3
        lda #' '
        jsr sb_char
        jmp @what
:       sec
        sbc #60
        asl a
        tax
        lda colw,x
        ldy colw+1,x
        jsr cell_ay
        lda t0
        cmp #61
        bcc @d
        cmp #63
        bcs @d
@what:  ldx cnt
        lda q_what,x
        asl a
        tax
        lda whatw,x
        ldy whatw+1,x
        jmp cell_ay
@d:     rts
colw:   .addr ls_colour, ls_below, ls_whole, ls_unsure, ls_dash
whatw:  .addr ls_grey, ls_hues, ls_both, ls_qm
frw:    .addr ls_fn0, ls_fn1, ls_fn2, ls_unsure, ls_dash

; ── the code (docs § Quick test), format 3: 114 bits -> 24 symbols, six
;    groups of four each with a check symbol (v0 + 3 v1 + 5 v2 + 7 v3 +
;    9 grp + 1) mod 32. A colour screen's byte: WHERE and WHAT packed ──────
make_code:
        ldx #15
        lda #0
:       sta bitbuf,x
        dex
        bpl :-
        sta bpos
        lda #3                  ; format version
        ldx #3
        jsr putb
        lda st_std
        jsr putb1
        lda st_cpu
        jsr putb1
        lda st_aux
        jsr putb1
        lda st_enh
        jsr putb1
        lda q_ans
        ldx #2
        jsr putb
        lda #1
        sta cnt
@a:     ldx cnt
        jsr qdesc
        ldy #D_BN + 1
        lda (p2),y
        and #M_FRINGE
        beq @col
        ldx cnt
        lda q_ans,x
        ldx #3
        jsr putb
        jmp @nx
@col:   ldx cnt
        lda q_ans,x
        cmp #60
        bcs @k
        asl a                   ; the marker: line * 4 + WHAT
        asl a
        ora q_what,x
        jmp @p
@k:     tay
        lda pack_tab-60,y
        cpy #61
        bcc @p
        cpy #63
        bcs @p
        ora q_what,x            ; below / whole: + WHAT
@p:     ldx #8
        jsr putb
@nx:    inc cnt
        lda cnt
        cmp #QUICK_N + 1
        bne @a
        lda #0                  ; read back 5 bits at a time
        sta bpos
        ldy #0                  ; codebuf index (after the length)
        sty t7                  ; the group
@g:     lda t7                  ; check = 9 grp + 1
        asl a
        asl a
        asl a
        adc t7
        adc #1
        sta t6
        ldx #0
@s:     stx t5
        sty t4
        jsr get5
        ldy t4
        tax
        lda alphabet,x
        sta codebuf+1,y
        iny
        txa                     ; check += w * v
        ldx t5
        sty t4
        ldy weight,x
@m:     pha
        clc
        adc t6
        sta t6
        pla
        dey
        bne @m
        ldy t4
        ldx t5
        inx
        cpx #4
        bne @s
        lda t6
        and #31
        tax
        lda alphabet,x
        sta codebuf+1,y
        iny
        inc t7
        lda t7
        cmp #6
        beq @end
        lda #'-'
        sta codebuf+1,y
        iny
        jmp @g
@end:   sty codebuf
        rts
pack_tab: .byte 248, 240, 244, 249, 250   ; colour, below, whole, not sure, none
weight: .byte 1, 3, 5, 7
alphabet: .byte "23456789ABCDEFGHJKLMNPQRSTUVWXYZ"

putb1:  ldx #1
putb:   sta t0                  ; A = value, X = bits (1..8), MSB first
        stx t1
        lda #8                  ; shift left by 8 - X
        sec
        sbc t1
        tax
        beq @go
:       asl t0
        dex
        bne :-
@go:    asl t0
        bcc @z
        lda bpos
        and #7
        tax
        lda bpos
        lsr a
        lsr a
        lsr a
        tay
        lda bitbuf,y
        ora bitmask,x
        sta bitbuf,y
@z:     inc bpos
        dec t1
        bne @go
        rts
get5:   lda #0
        sta t0
        lda #5
        sta t1
@l:     lda bpos
        and #7
        tax
        lda bpos
        lsr a
        lsr a
        lsr a
        tay
        lda bitbuf,y
        and bitmask,x
        cmp #1
        rol t0
        inc bpos
        dec t1
        bne @l
        lda t0
        rts
bitmask: .byte $80, $40, $20, $10, 8, 4, 2, 1

; ── strings ─────────────────────────────────────────────────────────────────
; English only: a fixed screen's computed rows (as the other groups)
s_comp:  STR "COMPUTED"
s_nob:   STR " NO BURST "
s_even:  STR " EVEN"
s_odd:   STR " ODD"
s_noband: STR "NO BAND: EVERY LINE 4 STATES"
s_st1:   STR "STATES 1ST "
s_rest:  STR " REST "
s_exit:  STR " EXIT "
s_trap:  STR " TRAP "
s_in:    STR "IN"
s_out:   STR "OUT"
s_jvc:   STR "JVC TM-1010PN"
s_phil:  STR "PHILIPS CM8802"
s_other: STR "?"
s_dash:  STR "-"

; English / French (no accents: the character set has none)
        LS ls_full,   "FULL",                 "TEXTE"
        LS ls_a,      "A",                    "A"
        LS ls_b,      "B",                    "B"
        LS ls_kept,   "KEPT",                 "GARDE"
        LS ls_before, "BEFORE",               "AVANT"
        LS ls_after,  "AFTER",                "APRES"
        LS ls_quick,  "QUICK TEST ",          "TEST RAPIDE "
        LS ls_ibars,  "BARS: A BAD PART?",    "BARRES: UN DEFAUT ?"
        LS ls_ilow,   "BARS AND REFERENCE",   "BARRES ET REFERENCE"
        LS ls_ref,    "REFERENCE",            "REFERENCE"
        LS ls_itext,  "THE TEXT, CLOSE UP",   "LE TEXTE, DE PRES"
        LS ls_qkeys,  "<- BACK SPACE SKIP ESC", "<- RETOUR ESP PASSE ESC"
        LS ls_comp,   "COMPUTED: ",           "CALCUL: "
        LS ls_trin,   "TRAP IN",              "PIEGE OUI"
        LS ls_trout,  "TRAP OUT",             "PIEGE NON"
        LS ls_film,   " FILM",                " FILM"
        LS ls_hold,   " HOLD",                " PAUSE"
        LS ls_nob,    "NO BURST ",            "SANS SALVE "
        LS ls_lines,  " LINES ",              " "
        LS ls_even,   "EVEN",                 "PAIR"
        LS ls_odd,    "ODD",                  "IMPAIR"
        LS ls_states, "STATES 1ST",           "ETATS 1E"
        LS ls_rest,   " REST",                " SUITE"
        LS ls_end,    " END",                 " FIN"
        LS ls_flines, "LINES",                "LIGNES"
        LS ls_fsched, "SCHEDULE",             "MODE"
        LS ls_fentry, "ENTRY",                "ENTREE"
        LS ls_foff,   "OFF AT",               "OFF A"
        LS ls_fon,    "ON AT",                "ON A"
        LS ls_fexit,  "EXIT",                 "SORTIE"
        LS ls_fgap,   "GAP",                  "ECART"
        LS ls_labkeys,"UP DN FIELD +- VALUE R FILM ? HELP","FLECHES CHAMP +- VALEUR R FILM ? AIDE"
        LS ls_w0,     "0 ALL IN COLOUR",      "0 TOUT EN COULEUR"
        LS ls_w1,     "1 TOP OF THE BARS",    "1 HAUT DES BARRES"
        LS ls_w2,     "2 ALL THE BARS",       "2 TOUTES LES BARRES"
        LS ls_w3,     "3 BARS + REFERENCE",   "3 BARRES+REFERENCE"
        LS ls_wq,     "? NOT SURE",           "? PAS SUR"
        LS ls_m0,     "+ - < > MOVE LINE",    "+ - < > BOUGE TRAIT"
        LS ls_m1,     "ON 1ST COLOUR LINE",   "SUR 1RE LIGNE COUL."
        LS ls_m3,     "RETURN OK",            "RETURN VALIDE"
        LS ls_m4,     "LINE ",                "LIGNE "
        LS ls_m5,     "DEL CANCEL",           "SUPPR ANNULE"
        LS ls_h0,     "WHAT IS DISTURBED?",   "QUE VOYEZ-VOUS ?"
        LS ls_h1,     "G GREY",               "G GRIS"
        LS ls_h2,     "H WRONG HUES",         "H TEINTES FAUSSES"
        LS ls_h3,     "B BOTH",               "B LES DEUX"
        LS ls_f0,     "COLOUR FRINGES",       "FRANGES COLOREES"
        LS ls_f1,     "ON THE TEXT?",         "SUR LE TEXTE ?"
        LS ls_f2,     "0 NONE",               "0 AUCUNE"
        LS ls_f3,     "1 SLIGHT",             "1 LEGERES"
        LS ls_f4,     "2 STRONG",             "2 FORTES"
        LS ls_rtitle, "RESULT: SEND A PHOTO OF THIS SCREEN","RESULTAT: ENVOYEZ UNE PHOTO DE L'ECRAN"
        LS ls_mon,    "MONITOR ",             "MONITEUR "
        LS ls_rkeys,  "<- BACK  Q AGAIN  L LAB  ESC LIST","<- RETOUR  Q REFAIRE  L LABO  ESC LISTE"
        LS ls_top,    "TOP ",                 "HAUT "
        LS ls_colour, "COLOUR",               "COULEUR"
        LS ls_below,  "BARS ",                "BARRES "
        LS ls_whole,  "WHOLE ",               "TOUT "
        LS ls_unsure, "NOT SURE",             "PAS SUR"
        LS ls_dash,   "-",                    "-"
        LS ls_grey,   "GREY",                 "GRIS"
        LS ls_hues,   "HUES",                 "TEINTE"
        LS ls_both,   "BOTH",                 "MIXTE"
        LS ls_qm,     "?",                    "?"
        LS ls_fn0,    "NO FRINGE",            "SANS FRANGE"
        LS ls_fn1,    "SLIGHT",               "LEGERES"
        LS ls_fn2,    "STRONG",               "FORTES"

tp_start:   .addr tl_start, tl_start_fr
tp_monitor: .addr tl_monitor, tl_monitor_fr
tp_cont2:   .addr tl_cont2, tl_cont2
tp_labhelp: .addr tl_labhelp, tl_labhelp_fr

tl_start:
        TL 0, 0, "POM2 CALIBRATION 2"
        TL 0, 4, "Q    QUICK TEST, ABOUT 5 MINUTES"
        TL 5, 6, "15 PICTURES, ONE QUESTION EACH."
        TL 5, 7, "AT THE END, TAKE A PHOTO OF THE"
        TL 5, 8, "RESULT AND SEND IT. THAT IS ALL."
        TL 0, 11, "V    VERSION FRANCAISE"
        TL 0, 15, "FOR THE CURIOUS:"
        TL 0, 17, "L    TEXT BAND LAB, LIVE"
        TL 0, 18, "ESC  ALL THE SCREENS"
        TL 0, 22, "NOTHING IS WRITTEN TO THE DISK."
        .byte $FF
tl_start_fr:
        TL 0, 0, "POM2 CALIBRATION 2"
        TL 0, 4, "Q    TEST RAPIDE, 5 MINUTES ENVIRON"
        TL 5, 6, "15 IMAGES, UNE QUESTION A CHAQUE"
        TL 5, 7, "FOIS. A LA FIN, PRENEZ LE RESULTAT"
        TL 5, 8, "EN PHOTO ET ENVOYEZ-LA. C'EST TOUT."
        TL 0, 11, "V    ENGLISH VERSION"
        TL 0, 15, "POUR LES CURIEUX:"
        TL 0, 17, "L    LABO DE LA BANDE DE TEXTE"
        TL 0, 18, "ESC  TOUS LES ECRANS"
        TL 0, 22, "RIEN N'EST ECRIT SUR LA DISQUETTE."
        .byte $FF
tl_labhelp_fr:
        TL 0, 0, "LABO: AIDE"
        TL 0, 3, "FLECHES  CHOISIR UN REGLAGE"
        TL 0, 4, "+ - < >  LE CHANGER DE 1 OU DE 8"
        TL 0, 5, "S        PRESELECTION A, PUIS B"
        TL 0, 6, "R FILM: 1 A 24 LIGNES    H PAUSE"
        TL 0, 8, "LIGNES   LIGNES DE TEXTE DE LA BANDE"
        TL 0, 9, "MODE     TEXTE: TEXTE TOUT DU LONG,"
        TL 0, 10, "         CHAQUE LIGNE PERD SA SALVE"
        TL 0, 11, "         GARDE: TEXTE OFF A G, ON A T:"
        TL 0, 12, "         CHAQUE LIGNE GARDE SA SALVE."
        TL 0, 13, "OFF A = G   ON A = T"
        TL 0, 14, "ENTREE   1RE LIGNE: TEXTE ON A G (AVANT"
        TL 0, 15, "         SA SALVE) OU A T (APRES)"
        TL 0, 16, "SORTIE   TEXTE OFF, LIGNE SOUS LA BANDE"
        TL 0, 17, "ECART    LIGNES NOIRES SOUS LA BANDE"
        TL 0, 20, "UNE TOUCHE: RETOUR AU LABO"
        .byte $FF
tl_cont2:
        TL 0, 0, "POM2 CALIBRATION 2 - G: TEXT BAND"
        TL 0, 14, "G2-G16: THE QUICK TEST, IN ORDER."
        TL 0, 23, "Q QUICK  L LAB  R RESULT  TAB PAGE 1"
        .byte $FF
tl_monitor:
        TL 0, 0, "QUICK TEST"
        TL 0, 2, "SET COLOUR, BRIGHTNESS AND CONTRAST TO"
        TL 0, 3, "THE MIDDLE. ON EACH PICTURE:"
        TL 0, 5, "1. LOOK AT THE TOP OF THE BARS, JUST"
        TL 3, 6, "UNDER THE TEXT. GREY? WRONG HUES?"
        TL 0, 8, "2. NO: KEY 0. YES: KEY 1, AND A WHITE"
        TL 3, 9, "LINE APPEARS ON EACH SIDE."
        TL 0, 11, "3. BRING IT WITH + AND - TO WHERE THE"
        TL 3, 12, "COLOUR COMES BACK, THEN RETURN."
        TL 0, 14, "IN DOUBT, ? IS A GOOD ANSWER."
        TL 0, 15, "THE LEFT ARROW GOES BACK."
        TL 0, 18, "YOUR MONITOR? (STARTS THE TEST)"
        TL 2, 20, "J  JVC TM-1010PN"
        TL 2, 21, "P  PHILIPS CM8802"
        TL 2, 22, "O  ANOTHER (TELL US WHICH)"
        .byte $FF
tl_monitor_fr:
        TL 0, 0, "TEST RAPIDE"
        TL 0, 2, "METTEZ COULEUR, LUMINOSITE, CONTRASTE"
        TL 0, 3, "AU MILIEU. SUR CHAQUE IMAGE:"
        TL 0, 5, "1. REGARDEZ LE HAUT DES BARRES, SOUS LE"
        TL 3, 6, "TEXTE: GRIS OU TEINTES FAUSSES ?"
        TL 0, 8, "2. NON: TOUCHE 0. OUI: TOUCHE 1, ET UN"
        TL 3, 9, "TRAIT BLANC APPARAIT DE CHAQUE COTE."
        TL 0, 11, "3. AMENEZ-LE AVEC + ET - OU LA COULEUR"
        TL 3, 12, "REVIENT, PUIS RETURN."
        TL 0, 14, "UN DOUTE ? LA TOUCHE ? EST FAITE POUR."
        TL 0, 15, "LA FLECHE GAUCHE REVIENT EN ARRIERE."
        TL 0, 18, "VOTRE MONITEUR ? (LANCE LE TEST)"
        TL 2, 20, "J  JVC TM-1010PN"
        TL 2, 21, "P  PHILIPS CM8802"
        TL 2, 22, "O  UN AUTRE (DITES-NOUS LEQUEL)"
        .byte $FF

; The lab's English help: in main RAM, the language card being full.
        .segment "CODE"
tl_labhelp:
        TL 0, 0, "LAB: HELP"
        TL 0, 3, "UP DOWN  CHOOSE A SETTING"
        TL 0, 4, "+ - < >  CHANGE IT BY 1 OR 8"
        TL 0, 5, "S        PRESET A, THEN B"
        TL 0, 6, "R FILM: 1 TO 24 LINES    H PAUSE"
        TL 0, 8, "LINES    TEXT LINES IN THE BAND"
        TL 0, 9, "SCHEDULE FULL: TEXT ALL ALONG, EACH"
        TL 0, 10, "         LINE LOSES ITS BURST."
        TL 0, 11, "         KEPT: TEXT OFF AT G, ON AT T:"
        TL 0, 12, "         EACH LINE KEEPS ITS BURST."
        TL 0, 13, "OFF AT = G   ON AT = T"
        TL 0, 14, "ENTRY    1ST LINE: TEXT ON AT G (BEFORE"
        TL 0, 15, "         ITS BURST) OR AT T (AFTER)"
        TL 0, 16, "EXIT     TEXT OFF, LINE UNDER THE BAND"
        TL 0, 17, "GAP      BLACK LINES UNDER THE BAND"
        TL 0, 20, "ANY KEY: BACK TO THE LAB"
        .byte $FF
